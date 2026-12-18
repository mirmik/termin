#include <termin/render/cloud_shadow_pass.hpp>

#include "atmosphere_field.hpp"

#include <algorithm>
#include <cmath>
#include <core/tc_scene_render_state.h>
#include <cstring>
#include <limits>
#include <tcbase/tc_log.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/frame_graph_resource_registry.hpp>
#include <termin/render/scene_render_services.hpp>
#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

namespace termin {
    namespace {
        constexpr const char* shader_id = "termin-engine-cloud-shadow";
        constexpr unsigned tiles = 4;
        struct CloudMapParams {
            atmosphere_detail::Field field;
            CloudProjection projection;
        };
        static_assert(sizeof(CloudMapParams) == sizeof(atmosphere_detail::Field) + sizeof(CloudProjection));

        // Project along the selected sun onto the plane furthest from it.
        // Camera state and absolute time never enter the cache key.
        CloudMapParams map_params(const CloudShadowPass& pass, const SceneRenderServices& services) {
            CloudMapParams result{};
            auto& projection = result.projection;
            projection.sun = -1;
            const auto* a = tc_scene_get_atmosphere(services.scene.handle());
            const int sun = atmosphere_detail::select_sun(services.lights);
            if (!a || !pass.shadows_enabled || sun < 0)
                return result;

            const auto& d = services.lights[sun].direction;
            if (std::abs(d.z) <= 0.01 * std::hypot(d.x, d.y, d.z))
                return result;

            auto& field = result.field;
            field = atmosphere_detail::pack_field(a, true);
            float low = std::numeric_limits<float>::max(), high = -low;
            for (auto* layer : {&field.lower, &field.upper}) {
                if (layer->coverage >= 1 || layer->coverage == 0 || layer->density == 0)
                    layer->shift_x = layer->shift_y = 0;
                if (layer->coverage > 0 && layer->density > 0) {
                    low = std::min(low, layer->bottom);
                    high = std::max(high, layer->top);
                }
            }
            for (uint32_t i = 0; i < field.volume_count; ++i) {
                const auto& region = field.volumes[i].region;
                low = std::min(low, region.center[2] - region.radii[2]);
                high = std::max(high, region.center[2] + region.radii[2]);
            }
            if (!(low < high))
                return result;

            projection.origin_x = pass.center_x - 0.5f * pass.size_m;
            projection.origin_y = pass.center_y - 0.5f * pass.size_m;
            projection.size_m = pass.size_m;
            projection.resolution = float(pass.resolution);
            projection.slope_x = float(d.x / d.z);
            projection.slope_y = float(d.y / d.z);
            projection.start_z = d.z < 0 ? low : high;
            projection.end_z = d.z < 0 ? high : low;
            projection.sun = sun;
            projection.steps = pass.light_steps;
            return result;
        }

        // Never rely on bilinear filtering to recover a missing thin shadow.
        // Partition once for the view. Local chords live in the lookup UBO
        // only, so their XY motion cannot invalidate the remaining atlas.
        bool split_shadow_sources(atmosphere_detail::Field& field, CloudProjection& lookup) {
            if (lookup.sun < 0)
                return false;
            const float dx = lookup.size_m / lookup.resolution;
            const float dz = std::abs(lookup.end_z - lookup.start_z) / float(tiles * tiles - 1);
            uint32_t kept = 0;
            for (uint32_t i = 0; i < field.volume_count; ++i) {
                const auto& v = field.volumes[i];
                const auto& r = v.region;
                if (std::min(r.radii[0], r.radii[1]) >= 2 * dx && r.radii[2] >= dz) {
                    field.volumes[kept++] = v;
                    continue;
                }
                const auto index = lookup.direct_count++;
                lookup.local[index] = r;
                lookup.density[index] = v.density;
                for (int j = 0; j < 2; ++j) {
                    const float slope = j == 0 ? lookup.slope_x : lookup.slope_y;
                    const float center = r.center[j] - slope * (r.center[2] - lookup.start_z);
                    const float radius = r.radii[j] + std::abs(slope) * r.radii[2];
                    lookup.bounds[j] = index ? std::min(lookup.bounds[j], center - radius) : center - radius;
                    lookup.bounds[j + 2] = index ? std::max(lookup.bounds[j + 2], center + radius) : center + radius;
                }
            }
            std::fill(field.volumes + kept, field.volumes + field.volume_count, atmosphere_detail::Volume{});
            field.volume_count = kept;
            const auto active = [](const auto& layer) { return layer.density > 0 && layer.coverage > 0; };
            if (!kept && !active(field.lower) && !active(field.upper))
                lookup.steps = 0; // All extinction comes from local chords.
            return lookup.steps > 0;
        }

        FrameGraphResource* create_resource(const ResourceSpec&) {
            return new CloudShadowResource();
        }
        FrameGraphResourceSampledTexture sampled_texture(const FrameGraphResource& value) {
            return {.texture = static_cast<const CloudShadowResource&>(value).texture,
                    .kind = FrameGraphResourceSampledTextureKind::Color};
        }
    } // namespace

    bool register_cloud_shadow_resource_type() {
        const FrameGraphResourceTypeDescriptor descriptor{
            .resource_type = "cloud_shadow", .create = create_resource, .sampled_texture = sampled_texture};
        return frame_graph_resource_type_matches(descriptor) || register_frame_graph_resource_type(descriptor);
    }

    const CloudShadowResource* CloudShadowResource::require(const ExecuteContext& ctx, const std::string& name) {
        const auto* value = ctx.get_frame_graph_resource_as<CloudShadowResource>(name);
        if (!value || !value->texture || !value->sampler || !value->tile) {
            tc::Log::error("[CloudShadow] missing or incomplete map '%s'", name.c_str());
            return nullptr;
        }
        return value;
    }

    void CloudShadowResource::bind(tgfx::RenderContext2& render) const {
        render.bind_uniform_data("cloud_projection", &projection, sizeof(projection));
        render.bind_texture("cloud_shadow", texture, sampler);
    }

    struct CloudShadowPass::Cache {
        atmosphere_detail::NoiseTile tile;
        tgfx::IRenderDevice* device = nullptr;
        std::weak_ptr<const void> lifetime;
        tgfx::TextureHandle atlas{};
        tgfx::SamplerHandle sampler{};
        tc_shader_handle shader = tc_shader_handle_invalid();
        CloudMapParams last{};
        uint32_t allocated_side = 0;
        bool valid = false;

        ~Cache() {
            if (atlas && !lifetime.expired())
                device->destroy(atlas);
        }

        bool update(tgfx::RenderContext2& render, const CloudMapParams& params) {
            if (valid && !std::memcmp(&params, &last, sizeof(last)))
                return true;

            valid = false;
            const uint32_t side = tiles * uint32_t(params.projection.resolution);
            if (!atlas || !sampler || side != allocated_side) {
                if (atlas)
                    device->destroy(atlas);
                atlas = {};
                allocated_side = 0;
                tgfx::TextureDesc desc{};
                desc.width = desc.height = side;
                desc.format = tgfx::PixelFormat::R16F;
                desc.usage =
                    tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopySrc;
                atlas = device->create_texture(desc);
                tgfx::SamplerDesc filter{};
                filter.address_u = filter.address_v = tgfx::AddressMode::ClampToEdge;
                sampler = device->ensure_sampler(filter);
                if (!atlas || !sampler) {
                    tc::Log::error("[CloudShadowPass] failed to allocate %u x %u R16F atlas or sampler", side, side);
                    return false;
                }
                allocated_side = side;
            }

            Tgfx2ShaderView resolved;
            const auto vertex = render.fsq_vertex_shader();
            if (!vertex || !builtin_shader_resolve_tgfx2(shader_id, &shader, device, &resolved) ||
                !resolved.fragment_shader) {
                tc::Log::error("[CloudShadowPass] missing fullscreen shader");
                return false;
            }
            tgfx::RenderPassDesc pass;
            pass.colors.push_back({.texture = atlas, .resolve_texture = {}, .load = tgfx::LoadOp::DontCare});
            if (!render.begin_pass(pass)) {
                tc::Log::error("[CloudShadowPass] cannot open atlas pass");
                return false;
            }
            render.set_viewport(0, 0, int(side), int(side));
            render.set_depth_test(false);
            render.set_depth_write(false);
            render.set_blend(false);
            render.set_cull(tgfx::CullMode::None);
            render.clear_resource_bindings();
            render.bind_shader(vertex, resolved.fragment_shader);
            render.use_shader_resource_layout(resolved.resolved_shader);
            render.bind_uniform_data("cloud_map", &params, sizeof(params));
            render.bind_texture("coverage_tile", tile.texture, tile.sampler);
            render.draw_fullscreen_quad();
            render.end_pass();
            last = params;
            valid = true;
            return true;
        }
    };

    CloudShadowPass::CloudShadowPass() {
        set_pass_name("Cloud Shadows");
        link_to_type_registry("CloudShadowPass");
    }

    CloudShadowPass::~CloudShadowPass() = default;
    void CloudShadowPass::destroy() {
        cache_.reset();
    }

    std::vector<ResourceSpec> CloudShadowPass::get_resource_specs() const {
        return {ResourceSpec{output_res, "cloud_shadow", std::nullopt, std::nullopt, std::nullopt}};
    }

    void CloudShadowPass::collect_scene_shader_usages(tc_scene_handle,
                                                      const std::function<void(TcShader)>& emit) const {
        if (emit)
            emit(TcShader(tgfx::register_builtin_shader_from_catalog(shader_id)));
    }

    void CloudShadowPass::execute(ExecuteContext& ctx) {
        auto* output = ctx.get_frame_graph_resource_as<CloudShadowResource>(output_res);
        if (!output) {
            tc::Log::error("[CloudShadowPass] output '%s' is not a cloud_shadow resource", output_res.c_str());
            return;
        }
        output->texture = {};
        output->tile = nullptr;
        const auto* services = require_scene_render_services(ctx, "CloudShadowPass");
        if (!services || !ctx.ctx2 || !std::isfinite(size_m) || size_m <= 0 || !std::isfinite(center_x) ||
            !std::isfinite(center_y) || resolution < 1 || resolution > 1024 || light_steps < 1 || light_steps > 128) {
            tc::Log::error("[CloudShadowPass] expected a scene, a finite square, 1..1024 texels and 1..128 steps");
            return;
        }
        auto& device = ctx.ctx2->device();
        const auto& caps = device.capabilities();
        if (device.backend_type() != tgfx::BackendType::Vulkan ||
            tiles * unsigned(resolution) > caps.max_texture_dimension_2d) {
            tc::Log::error("[CloudShadowPass] requires Vulkan and support for a %u texel atlas",
                           tiles * unsigned(resolution));
            return;
        }
        if (!cache_ || cache_->device != &device || cache_->lifetime.expired()) {
            cache_ = std::make_unique<Cache>();
            cache_->device = &device;
            cache_->lifetime = device.lifetime_token();
        }
        if (!cache_->tile.prepare(device))
            return;

        auto params = map_params(*this, *services);
        output->projection = params.projection;
        const bool needs_atlas = split_shadow_sources(params.field, output->projection);
        if (needs_atlas && !cache_->update(*ctx.ctx2, params))
            return;

        // No atlas read when disabled or entirely local. The existing RG8
        // binding keeps the descriptor complete without an extra draw.
        output->tile = &cache_->tile;
        output->texture = needs_atlas ? cache_->atlas : cache_->tile.texture;
        output->sampler = needs_atlas ? cache_->sampler : cache_->tile.sampler;
    }

    void CloudShadowPass::register_type() {
        auto descriptor =
            FramePassTypeDescriptorBuilder::native<CloudShadowPass>("CloudShadowPass", "termin-render-passes");
        auto& inspect = descriptor.inspect();
        _register_inspect_output_res(inspect);
        _register_inspect_shadows_enabled(inspect);
        _register_inspect_center_x(inspect);
        _register_inspect_center_y(inspect);
        _register_inspect_size_m(inspect);
        _register_inspect_resolution(inspect);
        _register_inspect_light_steps(inspect);
        _register_inspect_metadata_graph(inspect);
        (void)descriptor.commit();
    }
} // namespace termin

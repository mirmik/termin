#include <termin/render/cloud_shadow_pass.hpp>
#include <termin/render/standard_deferred_lighting_pass.hpp>

#include <algorithm>
#include <array>
#include <span>

#include <tcbase/tc_log.hpp>
#include <termin/lighting/environment_lighting.hpp>
#include <termin/lighting/lighting_ubo.hpp>
#include <termin/render/camera_capability.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/scene_render_services.hpp>
#include <termin/render/shader_resource_apply.hpp>
#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

#include "shadow_bindings.hpp"

extern "C" {
#include <core/tc_scene_render_state.h>
#include <tgfx/resources/tc_shader.h>
}

namespace termin {
    namespace {

        constexpr const char* DEFERRED_LIGHTING_SHADER_UUID = "termin-engine-standard-deferred-lighting";
        constexpr const char* DEFERRED_LIGHTING_MSAA4_SHADER_UUID = "termin-engine-standard-deferred-lighting-msaa4";
    } // namespace

    StandardDeferredLightingPass::StandardDeferredLightingPass() {
        set_pass_name("StandardDeferredLighting");
    }

    std::set<const char*> StandardDeferredLightingPass::compute_reads() const {
        std::set<const char*> reads{
            base_ao_res.c_str(), normal_rough_res.c_str(), metal_emit_res.c_str(), depth_res.c_str(), background_res.c_str(),
        };
        if (!cloud_shadow_res.empty())
            reads.insert(cloud_shadow_res.c_str());
        if (!environment_res.empty())
            reads.insert(environment_res.c_str());
        if (!shadow_res.empty()) {
            reads.insert(shadow_res.c_str());
        }
        return reads;
    }

    std::set<const char*> StandardDeferredLightingPass::compute_writes() const {
        return {output_res.c_str()};
    }

    std::vector<ResourceSpec> StandardDeferredLightingPass::get_resource_specs() const {
        ResourceSpec color{output_res, "color_texture"};
        color.format = "rgba16f";
        return {std::move(color)};
    }

    void StandardDeferredLightingPass::execute(ExecuteContext& ctx) {
        if (!ctx.ctx2) {
            tc::Log::error("[StandardDeferredLightingPass] render context is unavailable");
            return;
        }
        const auto* services = require_scene_render_services(ctx, "StandardDeferredLightingPass");
        if (!services) {
            return;
        }

        auto& render = *ctx.ctx2;
        auto& device = render.device();
        const auto output = ctx.tex2_writes.find(output_res);
        if (output == ctx.tex2_writes.end() || !output->second) {
            tc::Log::error("[StandardDeferredLightingPass] output '%s' is unavailable", output_res.c_str());
            return;
        }
        const auto extent = device.texture_desc(output->second);
        if (extent.width == 0 || extent.height == 0 || extent.array_layers != 1 ||
            (extent.sample_count != 1 && extent.sample_count != 4)) {
            tc::Log::error("[StandardDeferredLightingPass] output '%s' must be a 1x or 4x 2D texture", output_res.c_str());
            return;
        }
        const bool msaa = extent.sample_count == 4;
        if (msaa && !device.capabilities().supports_sample_shading) {
            tc::Log::error("[StandardDeferredLightingPass] MSAA 4x requires sample shading and multisample loads");
            return;
        }

        struct Input {
            const char* uniform;
            const std::string& resource;
            bool depth = false;
            bool background = false;
            tgfx::TextureHandle texture{};
        };
        Input inputs[] = {
            {"u_base_ao", base_ao_res},
            {"u_normal_rough", normal_rough_res},
            {"u_metal_emit", metal_emit_res},
            {"u_scene_depth", depth_res, true},
            {"u_background", background_res, false, true},
        };
        for (auto& input : inputs) {
            const auto& textures = input.depth ? ctx.tex2_depth_reads : ctx.tex2_reads;
            const auto found = textures.find(input.resource);
            if (found == textures.end() || !found->second || found->second == output->second) {
                tc::Log::error("[StandardDeferredLightingPass] input '%s' must be available separately from the output",
                               input.resource.c_str());
                return;
            }
            input.texture = found->second;
            const auto desc = device.texture_desc(input.texture);
            const auto samples = input.background ? 1u : extent.sample_count;
            if (desc.width != extent.width || desc.height != extent.height || desc.sample_count != samples ||
                desc.array_layers != 1) {
                tc::Log::error("[StandardDeferredLightingPass] input '%s' must be a matching %ux 2D texture",
                               input.resource.c_str(), samples);
                return;
            }
        }

        const auto scene = services->scene.handle();
        const RenderCamera* camera = ctx.view.primary_view();
        RenderCameraSnapshot named_camera;
        if (!camera_name.empty()) {
            if (!resolve_named_render_camera_for_pass(scene,
                                                      camera_name.c_str(),
                                                      static_cast<double>(extent.width) / extent.height,
                                                      "StandardDeferredLightingPass",
                                                      named_camera)) {
                return;
            }
            camera = &named_camera.camera;
        }
        if (!camera) {
            tc::Log::error("[StandardDeferredLightingPass] no primary or named camera is available");
            return;
        }
        const Mat44 view = camera->get_view_matrix();
        Mat44 inverse_view_projection;
        if (!(camera->get_projection_matrix() * view).try_inverse(inverse_view_projection)) {
            tc::Log::error("[StandardDeferredLightingPass] view-projection matrix is singular");
            return;
        }
        const Mat44f inverse = inverse_view_projection.to_float();

        std::span<const ShadowMapArrayEntry> shadow_maps;
        if (!shadow_res.empty()) {
            const auto* resource = ctx.get_frame_graph_resource_as<ShadowMapArrayResource>(shadow_res);
            if (!resource) {
                tc::Log::error("[StandardDeferredLightingPass] shadow map array '%s' is unavailable", shadow_res.c_str());
                return;
            }
            shadow_maps = resource->entries;
        }
        const auto shadow_budget = std::min<size_t>(MAX_SHADOW_TEXTURES, device.capabilities().max_shadow_maps);
        auto bindings = pack_shadow_block(shadow_maps, services->lights, view.to_float(), shadow_budget);
        const auto& shadow_block = bindings.block;
        auto& shadow_textures = bindings.textures;
        const auto shadow_count = bindings.count;
        for (size_t i = 0; i < shadow_count; ++i) {
            if (!shadow_textures[i]) {
                tc::Log::error("[StandardDeferredLightingPass] shadow map %zu has no depth texture", i);
                return;
            }
        }
        size_t shadow_binding_count = shadow_count;
        if (device.backend_type() == tgfx::BackendType::D3D11 && shadow_count < shadow_budget) {
            const auto unused_depth = render.empty_depth_texture();
            if (!unused_depth) {
                return;
            }
            std::fill_n(shadow_textures.begin() + shadow_count, shadow_budget - shadow_count, unused_depth);
            shadow_binding_count = shadow_budget;
        }

        Vec3 ambient_color{1.0, 1.0, 1.0};
        float ambient_intensity = 0.1f;
        ShadowSettings shadow_settings;
        if (const auto* state = tc_scene_render_state_get(scene)) {
            const auto& lighting = state->lighting;
            ambient_color = {lighting.ambient_color.r, lighting.ambient_color.g, lighting.ambient_color.b};
            ambient_intensity = lighting.ambient_intensity;
            shadow_settings.method = lighting.shadow_method;
            shadow_settings.softness = lighting.shadow_softness;
            shadow_settings.bias = lighting.shadow_bias;
        }
        if (device_ != &device) {
            destroy();
            device_ = &device;
        }
        const EnvironmentLightingResource* environment = nullptr;
        if (!environment_res.empty()) {
            environment = ctx.get_frame_graph_resource_as<EnvironmentLightingResource>(environment_res);
            if (!environment || !environment->ready()) {
                tc::Log::error("[StandardDeferredLightingPass] missing or incomplete environment '%s'",
                               environment_res.c_str());
                return;
            }
        }
        const auto* bake = render_scene_baked_lighting(scene, ctx.render_item_snapshot);
        if (!sky_visibility_.prepare(device, tc_baked_lighting_field(bake), bake)) {
            return;
        }
        LightingUBO lighting;
        lighting.update_from_lights(services->lights, ambient_color, ambient_intensity, camera->get_position(),
                                    shadow_settings, environment != nullptr, sky_visibility_.params(), services->view_lighting,
                                    shadowed_light_mask(shadow_block, services->lights));

        const auto* uuid = msaa ? DEFERRED_LIGHTING_MSAA4_SHADER_UUID : DEFERRED_LIGHTING_SHADER_UUID;
        const CloudShadowResource* clouds = nullptr;
        if (!cloud_shadow_res.empty()) {
            clouds = CloudShadowResource::require(ctx, cloud_shadow_res);
            if (!clouds)
                return;
            uuid = msaa ? "termin-engine-standard-deferred-lighting-msaa4-clouds"
                        : "termin-engine-standard-deferred-lighting-clouds";
        }
        auto shader_handle = tgfx::register_builtin_shader_from_catalog(uuid);
        Tgfx2ShaderView shader;
        const auto vertex = render.fsq_vertex_shader();
        if (!vertex || !builtin_shader_resolve_tgfx2(uuid, &shader_handle, &device, &shader) ||
            !shader.fragment_shader) {
            tc::Log::error("[StandardDeferredLightingPass] fullscreen shader is unavailable");
            return;
        }

        if (!nearest_sampler_) {
            tgfx::SamplerDesc sampler;
            sampler.min_filter = tgfx::FilterMode::Nearest;
            sampler.mag_filter = tgfx::FilterMode::Nearest;
            sampler.mip_filter = tgfx::FilterMode::Nearest;
            sampler.address_u = tgfx::AddressMode::ClampToEdge;
            sampler.address_v = tgfx::AddressMode::ClampToEdge;
            nearest_sampler_ = device.create_sampler(sampler);
        }
        if (!shadow_sampler_) {
            shadow_sampler_ = device.create_sampler(shadow_comparison_sampler_desc());
        }
        if (!nearest_sampler_ || !shadow_sampler_) {
            tc::Log::error("[StandardDeferredLightingPass] failed to create texture samplers");
            return;
        }

        const FrameGraphColorAttachment color{output_res.c_str(), tgfx::LoadOp::DontCare};
        tgfx::RenderPassDesc pass;
        if (!ctx.build_render_pass(std::span(&color, 1), nullptr, pass) || !render.begin_pass(pass)) {
            tc::Log::error("[StandardDeferredLightingPass] failed to begin fullscreen pass");
            return;
        }
        render.set_viewport(0, 0, static_cast<int>(extent.width), static_cast<int>(extent.height));
        render.set_depth_test(false);
        render.set_depth_write(false);
        render.set_blend(false);
        render.set_cull(tgfx::CullMode::None);
        render.clear_resource_bindings();
        render.bind_shader(vertex, shader.fragment_shader);
        render.use_shader_resource_layout(shader.resolved_shader);
        render.bind_uniform_data("u_deferred_params", inverse.data, sizeof(inverse.data));
        render.bind_uniform_data("lighting", &lighting.data, sizeof(lighting.data));
        render.bind_texture("sky_visibility", sky_visibility_.texture(), sky_visibility_.sampler());
        // Keep both descriptors valid even when the uniform disables IBL.
        // The visibility atlas is always a sampled 2D color texture.
        const auto sampler = environment ? environment->sampler : sky_visibility_.sampler();
        render.bind_texture("ibl_brdf_lut", environment ? environment->brdf_lut : sky_visibility_.texture(), sampler);
        render.bind_texture("ibl_prefiltered_specular",
                            environment ? environment->prefiltered_specular : sky_visibility_.texture(), sampler);
        if (clouds)
            clouds->bind(render);
        for (const auto& input : inputs) {
            const bool load_depth = input.depth && device.backend_type() == tgfx::BackendType::WebGPU;
            render.bind_texture(input.uniform, input.texture, load_depth ? tgfx::SamplerHandle{} : nearest_sampler_);
        }
        const auto* layout = shader.resolved_shader.get();
        if (bind_shadow_block_for_shader(render, layout, &shadow_block, sizeof(shadow_block)) &&
            bind_shadow_maps_for_shader(render, layout, std::span(shadow_textures.data(), shadow_binding_count),
                                       shadow_sampler_, shadow_binding_count)) {
            render.draw_fullscreen_quad();
        } else {
            tc::Log::error("[StandardDeferredLightingPass] shader shadow resource bindings are unavailable");
        }
        render.end_pass();
    }

    void StandardDeferredLightingPass::destroy() {
        sky_visibility_.destroy();
        if (device_) {
            if (nearest_sampler_) {
                device_->destroy(nearest_sampler_);
            }
            if (shadow_sampler_) {
                device_->destroy(shadow_sampler_);
            }
        }
        nearest_sampler_ = {};
        shadow_sampler_ = {};
        device_ = nullptr;
    }

    void StandardDeferredLightingPass::register_type() {
        auto descriptor = FramePassTypeDescriptorBuilder::native<StandardDeferredLightingPass>(
            "StandardDeferredLightingPass", "termin-render-passes");
        auto& inspect = descriptor.inspect();
        _register_inspect_base_ao_res(inspect);
        _register_inspect_normal_rough_res(inspect);
        _register_inspect_metal_emit_res(inspect);
        _register_inspect_depth_res(inspect);
        _register_inspect_background_res(inspect);
        _register_inspect_shadow_res(inspect);
        _register_inspect_environment_res(inspect);
        _register_inspect_cloud_shadow_res(inspect);
        _register_inspect_output_res(inspect);
        _register_inspect_camera_name(inspect);
        _register_inspect_metadata_graph(inspect);
        (void)descriptor.commit();
    }

} // namespace termin

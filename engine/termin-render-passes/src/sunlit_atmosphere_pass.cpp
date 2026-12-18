#include <termin/render/cloud_shadow_pass.hpp>
#include <termin/render/sunlit_atmosphere_pass.hpp>

#include <algorithm>
#include <cmath>
#include <span>

#include <core/tc_scene_render_state.h>
#include <tcbase/tc_log.hpp>
#include <termin/lighting/lighting_ubo.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/scene_render_services.hpp>
#include <termin/render/shader_resource_apply.hpp>
#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>

#include "atmosphere_field.hpp"
#include "shadow_bindings.hpp"

namespace termin {
    namespace {
        struct Sunlight {
            float emission[3];
            int sun;
            float light_distance;
            int light_steps;
            int stage;
            int skip_empty;
        };
        static_assert(sizeof(Sunlight) == 32);

        // These are static shader bindings, even if the scene has no shadow
        // casters. Match TERMIN_MAX_SHADOW_SAMPLERS in termin_shaderc.
        unsigned shadow_slots(const tgfx::BackendCapabilities& caps) {
            using Target = tgfx::ShaderArtifactTarget;
            auto profile = caps.shader_artifact_target;
            if (profile == Target::None)
                profile = tgfx::shader_artifact_target_for_backend(caps.backend);
            switch (profile) {
            case Target::Vulkan:
            case Target::OpenGL450:
            case Target::D3D11:
                return 16;
            case Target::OpenGL330:
            case Target::WebGL2:
                return 8;
            case Target::WebGPU:
                return 1;
            default:
                return 0;
            }
        }

    } // namespace

    // Only allocated for the optional two-draw path. Contains (inscatter,
    // transmittance) for this frame; no background colour or temporal history.
    struct SunlitAtmospherePass::Transfer {
        tgfx::IRenderDevice* device = nullptr;
        std::weak_ptr<const void> lifetime;
        tgfx::TextureHandle texture{};
        uint32_t width = 0, height = 0;
        Program reconstruction;

        ~Transfer() {
            if (texture && !lifetime.expired())
                device->destroy(texture);
        }

        bool ensure(tgfx::IRenderDevice& owner, const Inputs& inputs) {
            const auto w = (inputs.width + 1) / 2, h = (inputs.height + 1) / 2;
            if (texture && !lifetime.expired()) {
                if (device == &owner && width == w && height == h)
                    return true;
                device->destroy(texture);
            }
            texture = {};
            device = &owner;
            lifetime = owner.lifetime_token();
            tgfx::TextureDesc desc{};
            desc.width = width = w;
            desc.height = height = h;
            desc.format = tgfx::PixelFormat::RGBA16F;
            desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::Sampled;
            texture = owner.create_texture(desc);
            if (!texture) {
                tc::Log::error("[SunlitAtmospherePass] cannot allocate %u x %u RGBA16F transfer", width, height);
                return false;
            }
            return true;
        }
    };

    SunlitAtmospherePass::SunlitAtmospherePass()
        : AtmospherePass("SunlitAtmospherePass", "Sunlit Atmosphere", "termin-engine-sunlit-atmosphere") {}

    SunlitAtmospherePass::~SunlitAtmospherePass() = default;

    void SunlitAtmospherePass::destroy() {
        transfer_.reset();
        AtmospherePass::destroy();
    }

    const char* SunlitAtmospherePass::reconstruction_uuid() const {
        return cloud_shadow_res.empty() ? "termin-engine-atmosphere-reconstruct"
                                        : "termin-engine-atmosphere-reconstruct-clouds";
    }

    void SunlitAtmospherePass::collect_scene_render_usages(tc_scene_handle scene,
                                                           const std::function<void(TcShader)>& emit,
                                                           ScenePipelineSelection* selection) const {
        if (!half_resolution) {
            FogCompositionPass::collect_scene_render_usages(scene, emit, selection);
            return;
        }
        TcShader transfer(tgfx::register_builtin_shader_from_catalog(shader_uuid()));
        TcShader reconstruction(tgfx::register_builtin_shader_from_catalog(reconstruction_uuid()));
        if (emit) {
            emit(transfer);
            emit(reconstruction);
        }
        if (selection) {
            auto target = selection->target;
            target.color_formats[0] = tgfx::PixelFormat::RGBA16F;
            target.sample_count = 1;
            ScenePipelineSelection{target, selection->usages, selection->inputs}.add_fullscreen(transfer);
            selection->add_fullscreen(reconstruction);
        }
    }

    bool SunlitAtmospherePass::supports_profile(const tgfx::BackendCapabilities& caps) {
        const unsigned shadows = shadow_slots(caps);
        const unsigned textures = shadows + 3; // HDR, depth and the RG8 tile.
        return shadows && caps.max_shadow_maps >= shadows && caps.max_texture_units >= textures &&
               caps.max_fragment_texture_units >= textures;
    }

    std::set<const char*> SunlitAtmospherePass::compute_reads() const {
        auto reads = AtmospherePass::compute_reads();
        if (!cloud_shadow_res.empty())
            reads.insert(cloud_shadow_res.c_str());
        if (!shadow_res.empty())
            reads.insert(shadow_res.c_str());
        return reads;
    }

    void SunlitAtmospherePass::execute(ExecuteContext& ctx) {
        const auto* services = require_scene_render_services(ctx, "SunlitAtmospherePass");
        if (!services)
            return;
        const auto* camera = ctx.view.primary_view();
        if (!ctx.ctx2 || !camera || light_steps < 1 || light_steps > 128 || !std::isfinite(light_distance) ||
            light_distance <= 0) {
            tc::Log::error(
                "[SunlitAtmospherePass] expected a context, a camera, 1..128 light steps and positive distance");
            return;
        }
        auto& render = *ctx.ctx2;
        auto& device = render.device();
        const auto& caps = device.capabilities();
        const auto slots = shadow_slots(caps);
        const auto inputs_needed = 3u + unsigned(!cloud_shadow_res.empty()) + unsigned(half_resolution);
        if (!supports_profile(caps) || caps.max_fragment_texture_units < slots + inputs_needed ||
            caps.max_texture_units < slots + inputs_needed ||
            (inputs_needed > 3 && device.backend_type() != tgfx::BackendType::Vulkan)) {
            tc::Log::error("[SunlitAtmospherePass] unavailable shader profile or texture budget, "
                           "need %u shadow + %u inputs, limits are %u shadow, %u fragment, %u total",
                           slots,
                           inputs_needed,
                           caps.max_shadow_maps,
                           caps.max_fragment_texture_units,
                           caps.max_texture_units);
            return;
        }
        const CloudShadowResource* clouds = nullptr;
        if (!cloud_shadow_res.empty()) {
            clouds = CloudShadowResource::require(ctx, cloud_shadow_res);
            if (!clouds)
                return;
        }
        const auto scene = services->scene.handle();
        const auto* field = tc_scene_get_atmosphere(scene);
        Sunlight sunlight{};
        sunlight.sun = atmosphere_detail::select_sun(services->lights);
        sunlight.light_distance = light_distance;
        sunlight.light_steps = light_steps;
        if (field)
            std::copy_n(field->local_emission, 3, sunlight.emission);

        std::span<const ShadowMapArrayEntry> maps;
        if (!shadow_res.empty()) {
            const auto* resource = ctx.get_frame_graph_resource_as<ShadowMapArrayResource>(shadow_res);
            if (!resource) {
                tc::Log::error("[SunlitAtmospherePass] shadow map array '%s' is unavailable", shadow_res.c_str());
                return;
            }
            // ShadowPass publishes each light's cascades contiguously. Keep
            // their original indices into the view's selected light list.
            const auto& entries = resource->entries;
            const auto matches = [&](const auto& entry) {
                return entry.light_index == sunlight.sun;
            };
            const auto first = std::find_if(entries.begin(), entries.end(), matches);
            const auto end = std::find_if_not(first, entries.end(), matches);
            maps = std::span(first, end);
        }
        auto shadows = pack_shadow_block(maps, services->lights, camera->view.to_float(), slots);
        if (size_t(shadows.block.map_count) != maps.size() || std::any_of(shadows.textures.begin(),
                                                                          shadows.textures.begin() + shadows.count,
                                                                          [](auto texture) { return !texture; })) {
            tc::Log::error("[SunlitAtmospherePass] incomplete directional shadow textures");
            return;
        }
        const auto sampler = device.ensure_sampler(shadow_comparison_sampler_desc());
        if (!sampler) {
            tc::Log::error("[SunlitAtmospherePass] shadow comparison sampler is unavailable");
            return;
        }
        if (device.backend_type() == tgfx::BackendType::D3D11 && shadows.count < slots) {
            const auto unused = render.empty_depth_texture();
            if (!unused) {
                tc::Log::error("[SunlitAtmospherePass] cannot fill unused comparison slots");
                return;
            }
            std::fill(shadows.textures.begin() + shadows.count, shadows.textures.begin() + slots, unused);
            shadows.count = slots;
        }
        tc_scene_lighting scene_light;
        if (const auto* state = tc_scene_render_state_get(scene))
            scene_light = state->lighting;
        else
            tc_scene_lighting_init(&scene_light);
        ShadowSettings settings;
        // A single linear depth comparison is already 2x2 hardware PCF.
        // This setting affects the volume only, never the material shaders.
        settings.method = single_shadow_sample ? TC_SHADOW_METHOD_HARD : scene_light.shadow_method;
        settings.softness = scene_light.shadow_softness;
        settings.bias = scene_light.shadow_bias;
        const auto& ambient = scene_light.ambient_color;
        LightingUBO lighting;
        lighting.update_from_lights(services->lights,
                                    {ambient.r, ambient.g, ambient.b},
                                    scene_light.ambient_intensity,
                                    camera->get_position(),
                                    settings,
                                    false);

        Inputs inputs;
        const auto* tile = clouds ? clouds->tile : nullptr;
        if (!prepare_atmosphere(ctx, inputs, tile))
            return;
        sunlight.skip_empty = skip_empty ? 1 : 0;
        auto draw = [&](int stage) {
            const bool reconstruct = stage >= 2;
            const auto* id = reconstruct ? reconstruction_uuid() : shader_uuid();
            auto& program = reconstruct ? transfer_->reconstruction : main_program_;
            auto target = stage == 1 ? transfer_->texture : tgfx::TextureHandle{};
            if (!begin_draw(ctx, inputs, id, program, target))
                return false;
            bind_atmosphere(ctx, inputs, field, tile);
            const auto* layout = render.active_shader_resource_layout();
            if (!bind_shadow_block_for_shader(render, layout, &shadows.block, sizeof(shadows.block)) ||
                !bind_shadow_maps_for_shader(
                    render, layout, std::span(shadows.textures.data(), shadows.count), sampler, shadows.count)) {
                tc::Log::error("[SunlitAtmospherePass] shader has no usable shadow bindings");
                render.end_pass();
                return false;
            }
            sunlight.stage = stage;
            render.bind_uniform_data("lighting", &lighting.data, sizeof(lighting.data));
            render.bind_uniform_data("sunlight", &sunlight, sizeof(sunlight));
            if (clouds)
                clouds->bind(render);
            if (reconstruct)
                render.bind_texture("half_transfer", transfer_->texture);
            finish_composition(ctx);
            return true;
        };

        if (!half_resolution) {
            transfer_.reset();
            draw(0);
            return;
        }
        if (!transfer_)
            transfer_ = std::make_unique<Transfer>();
        if (!transfer_->ensure(device, inputs))
            return;
        const auto measured = [&](int stage, const char* name) {
            auto* capture = render.gpu_pass_capture();
            const auto index = capture ? capture->begin(name) : 0;
            const bool ok = draw(stage);
            if (capture)
                capture->end(index);
            return ok;
        };
        if (measured(1, "Atmosphere / Integrate"))
            measured(refine_edges ? 3 : 2, "Atmosphere / Reconstruct");
    }

    void SunlitAtmospherePass::register_type() {
        auto descriptor = FramePassTypeDescriptorBuilder::native<SunlitAtmospherePass>("SunlitAtmospherePass",
                                                                                       "termin-render-passes");
        auto& inspect = descriptor.inspect();
        _register_inspect_input_res(inspect);
        _register_inspect_linear_depth_res(inspect);
        _register_inspect_output_res(inspect);
        _register_inspect_output_res_target(inspect);
        _register_inspect_fog_enabled(inspect);
        _register_inspect_max_distance(inspect);
        _register_inspect_step_size(inspect);
        _register_inspect_shadow_res(inspect);
        _register_inspect_cloud_shadow_res(inspect);
        _register_inspect_light_steps(inspect);
        _register_inspect_half_resolution(inspect);
        _register_inspect_refine_edges(inspect);
        _register_inspect_skip_empty(inspect);
        _register_inspect_single_shadow_sample(inspect);
        _register_inspect_light_distance(inspect);
        _register_inspect_metadata_graph(inspect);
        (void)descriptor.commit();
    }
} // namespace termin

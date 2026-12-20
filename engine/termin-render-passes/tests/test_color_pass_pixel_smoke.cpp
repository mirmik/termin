#include <termin/camera/camera_component.hpp>
#include <termin/entity/unknown_component.hpp>
#include <termin/materials/surface_contract_registry.h>
#include <termin/render/color_pass.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/mesh_renderer.hpp>
#include <termin/render/render_engine.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/scene_render_services.hpp>
#include <termin/render/view_lighting.hpp>
#include <termin/tc_scene.hpp>

#include <components/mesh_component.hpp>

#include "thin_wall_probes.hpp"

#include <tgfx/resources/tc_material_registry.h>
#include <tgfx/resources/tc_mesh_registry.h>
#include <tgfx/resources/tc_primitive_mesh.h>
#include <tgfx/resources/tc_shader_registry.h>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>
#include <tgfx/tgfx_shader_handle.hpp>
#include <tgfx2/descriptors.hpp>
#include <tgfx2/device_factory.hpp>
#include <tgfx2/graphics_host.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>
#include <tgfx2/builtin_shader_sources.hpp>

extern "C" {
#include <core/tc_entity_pool.h>
#include <core/tc_scene_pool.h>
#include <core/tc_scene_render_state.h>
#include <termin_scene/internal/tc_scene_extension_registry.h>
}

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace {

    constexpr uint32_t kWidth = 64;
    constexpr uint32_t kHeight = 64;

    std::string captured_environment_lighting_error;
    bool conflicting_color_clears = false;

    void capture_color_clear_conflict(tc_log_level level, const char* message) {
        if (level == TC_LOG_ERROR && message && std::strstr(message, "conflicting color clears")) {
            conflicting_color_clears = true;
        }
    }

    void capture_environment_lighting_error(tc_log_level level, const char* message) {
        if (level == TC_LOG_ERROR && message && std::strstr(message, "environment lighting")) {
            captured_environment_lighting_error = message;
        }
    }

    constexpr const char* kColorPassSmokeShader = R"(
import termin_prelude;

struct PerFrame {
    column_major float4x4 u_view;
    column_major float4x4 u_projection;
    column_major float4x4 u_view_projection;
    column_major float4x4 u_inv_view;
    column_major float4x4 u_inv_proj;
    float4 u_camera_position;
    float2 u_resolution;
    float u_near;
    float u_far;
};

[[TerminScope("frame")]]
ConstantBuffer<PerFrame> per_frame;

struct DrawData {
    column_major float4x4 u_model;
};

[[TerminScope("draw")]]
ConstantBuffer<DrawData> draw_data;

struct SmokeMaterial {
    float4 u_color;
};

[[TerminScope("material")]]
ConstantBuffer<SmokeMaterial> material;

struct VertexInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    float4 tangent : TANGENT;
};

struct VertexOutput {
    float4 position : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal_world : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float3 tangent_world : TEXCOORD3;
    float3 bitangent_world : TEXCOORD4;
    float tbn_valid : TEXCOORD5;
};

[shader("vertex")]
VertexOutput vs_main(VertexInput input) {
    VertexOutput output;
    float4 world = mul(draw_data.u_model, float4(input.position, 1.0));
    output.position = termin_to_native_clip(mul(per_frame.u_view_projection, world));
    output.world_pos = world.xyz;
    output.normal_world = input.normal;
    output.uv = input.uv;
    output.tangent_world = input.tangent.xyz;
    output.bitangent_world = cross(input.normal, input.tangent.xyz) * input.tangent.w;
    output.tbn_valid = 1.0;
    return output;
}

struct FragmentInput {
    float4 screen_pos : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal_world : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float3 tangent_world : TEXCOORD3;
    float3 bitangent_world : TEXCOORD4;
    float tbn_valid : TEXCOORD5;
};

struct FragmentOutput {
    float4 color : SV_Target0;
};

[shader("fragment")]
FragmentOutput fs_main(FragmentInput input) {
    FragmentOutput output;
    output.color = material.u_color + float4(input.uv * 0.0, 0.0, 0.0);
    return output;
}
)";

    constexpr const char* kShadowSmokeEvaluator = R"slang(
import termin_prelude;

struct FragmentInput {
    float4 screen_pos : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal_world : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float3 tangent_world : TEXCOORD3;
    float3 bitangent_world : TEXCOORD4;
    float tbn_valid : TEXCOORD5;
};

struct SmokeMaterial {
    float4 u_color;
};

[[TerminScope("material")]]
ConstantBuffer<SmokeMaterial> material;

TerminStandardSurfaceV1 evaluate_standard_surface(FragmentInput input) {
    TerminStandardSurfaceV1 surface;
    surface.base_color = material.u_color.rgb;
    surface.normal_world = normalize(input.normal_world);
    surface.metallic = 0.0;
    surface.perceptual_roughness = 0.5;
    surface.occlusion = material.u_color.a;
    surface.emission = float3(0.0, 0.0, 0.08);
    surface.opacity = 1.0;
    return surface;
}
)slang";

    bool matches_clear_color(const float pixel[4]) {
        return pixel[0] >= 0.00f && pixel[0] < 0.08f && pixel[1] >= 0.01f && pixel[1] < 0.09f && pixel[2] >= 0.02f &&
               pixel[2] < 0.10f && pixel[3] > 0.95f;
    }

    bool matches_material_color(const float pixel[4]) {
        return pixel[0] > 0.08f && pixel[0] < 0.18f && pixel[1] > 0.66f && pixel[1] < 0.80f && pixel[2] > 0.18f &&
               pixel[2] < 0.32f && pixel[3] > 0.95f;
    }

    void print_pixel(const char* label, const float pixel[4]) {
        std::printf("%s: (%.3f %.3f %.3f %.3f)\n", label, pixel[0], pixel[1], pixel[2], pixel[3]);
    }

    bool existing_file(const std::filesystem::path& path) {
        std::error_code ec;
        return std::filesystem::is_regular_file(path, ec);
    }

    std::vector<std::filesystem::path> shaderc_candidates(const char* argv0) {
        std::vector<std::filesystem::path> candidates;

        if (const char* configured = std::getenv("TERMIN_SHADERC")) {
            if (configured[0] != '\0') {
                candidates.emplace_back(configured);
            }
        }

        if (argv0 && argv0[0] != '\0') {
            std::error_code ec;
            const std::filesystem::path exe_dir = std::filesystem::absolute(argv0, ec).parent_path();
            if (!ec && !exe_dir.empty()) {
                candidates.push_back(exe_dir / "termin_shaderc");
#ifdef _WIN32
                candidates.push_back(exe_dir / "termin_shaderc.exe");
#endif
            }
        }

        if (const char* sdk = std::getenv("TERMIN_SDK")) {
            if (sdk[0] != '\0') {
                candidates.push_back(std::filesystem::path(sdk) / "bin" / "termin_shaderc");
#ifdef _WIN32
                candidates.push_back(std::filesystem::path(sdk) / "bin" / "termin_shaderc.exe");
#endif
            }
        }

        candidates.push_back(std::filesystem::current_path() / "sdk" / "bin" / "termin_shaderc");
#ifdef _WIN32
        candidates.push_back(std::filesystem::current_path() / "sdk" / "bin" / "termin_shaderc.exe");
#endif
        return candidates;
    }

    void configure_shader_artifacts(const char* argv0, const std::filesystem::path& root) {
        for (const std::filesystem::path& candidate : shaderc_candidates(argv0)) {
            if (existing_file(candidate)) {
                termin::tgfx2_set_shader_compiler_path(candidate.string().c_str());
                break;
            }
        }

        termin::tgfx2_set_shader_artifact_root(root.string().c_str());
        termin::tgfx2_set_shader_cache_root((root / ".cache").string().c_str());
        termin::tgfx2_set_shader_dev_compile_enabled(true);
    }

    struct ScopedTempDirectory {
        std::filesystem::path path;

        ~ScopedTempDirectory() {
            std::filesystem::remove_all(path);
        }
    };

    termin::TcShader create_color_shader() {
        termin::TcShaderCreateInfo create_info{};
        create_info.sources.vertex = kColorPassSmokeShader;
        create_info.sources.fragment = kColorPassSmokeShader;
        create_info.sources.name = "ColorPassPixelSmokeMaterialShader";
        create_info.sources.vertex_entry = "vs_main";
        create_info.sources.fragment_entry = "fs_main";
        create_info.language = TC_SHADER_LANGUAGE_SLANG;
        create_info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
        return termin::TcShader::from_sources(create_info);
    }

    termin::TcMaterial create_color_material(const termin::TcShader& shader) {
        termin::TcMaterial material =
            termin::TcMaterial::create("ColorPassPixelSmokeMaterial", "termin-color-pass-pixel-smoke-material");
        if (!material.is_valid()) {
            return {};
        }

        auto draft = material.edit();
        tc_material_phase* phase = draft.add_phase(shader.handle, "opaque", 0);
        if (!phase) {
            return {};
        }

        phase->state = tc_render_state_opaque();
        phase->state.cull = 0;
        phase->state.depth_test = 0;
        phase->state.depth_write = 0;

        const float color[4] = {0.12f, 0.72f, 0.24f, 1.0f};
        if (!tc_material_phase_set_uniform(phase, "u_color", TC_UNIFORM_VEC4, color) || !draft.commit())
            return {};
        return material;
    }

    termin::TcShader create_shadow_smoke_shader() {
        tc_shader_fragment_input input{};
        std::snprintf(input.semantic, sizeof(input.semantic), "%s", "normal_world");
        input.type = TC_SHADER_CONTRACT_VALUE_FLOAT3;

        tc_shader_resource_requirement material{};
        std::snprintf(material.name, sizeof(material.name), "%s", "material");
        material.kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
        material.scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
        material.stage_mask = TC_SHADER_STAGE_FRAGMENT;
        material.size = 16;

        const tc_shader_surface_producer_desc producer = {
            TC_SHADER_SURFACE_PRODUCER_SCHEMA_VERSION,
            TC_STANDARD_PBR_SURFACE_CONTRACT_ID,
            TC_STANDARD_PBR_SURFACE_CONTRACT_VERSION,
            "TerminStandardSurfaceV1",
            "evaluate_standard_surface",
            kShadowSmokeEvaluator,
            "termin.surface.standard-pbr@1:forward-shadow-smoke:v1",
            &input,
            1u,
            &material,
            1u,
        };
        termin::TcShaderCreateInfo info{};
        info.sources.fragment = kShadowSmokeEvaluator;
        info.sources.name = "ColorPassShadowSmokeSurface";
        info.sources.fragment_entry = producer.evaluator_entry;
        info.uuid = "termin-color-pass-shadow-smoke-surface";
        info.language = TC_SHADER_LANGUAGE_SLANG;
        info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
        info.surface_producer = &producer;
        return termin::TcShader::from_sources(info);
    }

    termin::TcMesh create_shadow_smoke_mesh() {
        struct Vertex {
            float position[3];
            float normal[3];
            float uv[2];
            float tangent[4];
        };
        const Vertex vertices[] = {
            {{-0.35f, -0.5f, 0.5f}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}},
            {{0.35f, -0.5f, 0.5f}, {0, 0, 1}, {1, 0}, {1, 0, 0, 1}},
            {{0.35f, 0.5f, 0.5f}, {0, 0, 1}, {1, 1}, {1, 0, 0, 1}},
            {{-0.35f, 0.5f, 0.5f}, {0, 0, 1}, {0, 1}, {1, 0, 0, 1}},
        };
        const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
        const auto layout = tc_vertex_layout_pos_normal_uv_tangent();
        termin::TcMeshCreateInfo info;
        info.data = termin::TcMeshInterleavedDataView{vertices, 4, indices, 6, &layout};
        info.name = "ColorPassShadowSmokeReceiver";
        info.uuid_hint = "termin-color-pass-shadow-smoke-receiver";
        return termin::TcMesh::from_interleaved(info);
    }

    bool add_shadow_receiver(termin::TcSceneRef scene,
                             const termin::TcMesh& mesh,
                             const termin::TcShader& shader,
                             const char* name,
                             double x,
                             const std::array<float, 4>& color,
                             tc_entity_handle* static_receiver = nullptr) {
        auto material = termin::TcMaterial::create(name, name);
        auto draft = material.edit();
        auto* phase = material.is_valid() ? draft.add_phase(shader.handle, "opaque", 0) : nullptr;
        auto entity = scene.create_entity(name);
        if (!phase || !entity.valid()) {
            return false;
        }
        phase->state = tc_render_state_opaque();
        phase->state.cull = 0;
        phase->state.depth_test = 0;
        phase->state.depth_write = 0;
        if (!tc_material_phase_set_uniform(phase, "u_color", TC_UNIFORM_VEC4, color.data()) || !draft.commit())
            return false;
        const double position[] = {x, 0.0, 0.0};
        entity.set_local_position(position);
        auto* mesh_component = new termin::MeshComponent();
        mesh_component->set_mesh(mesh);
        entity.add_component(mesh_component);
        auto* renderer = new termin::MeshRenderer();
        renderer->set_material(material);
        if (static_receiver) {
            renderer->bake_static = true;
            *static_receiver = entity.handle();
        }
        entity.add_component(renderer);
        return true;
    }

    bool verify_forward_shadows(tgfx::RenderContext2& render, tgfx::TextureHandle target) {
        auto producer = create_shadow_smoke_shader();
        auto mesh = create_shadow_smoke_mesh();
        auto scene = termin::TcSceneRef::create("color-pass-shadow-smoke");
        termin::TcSceneRenderItemSource source(scene.handle());
        termin::RenderItemSnapshot snapshot;
        tc_entity_handle static_receiver = TC_ENTITY_HANDLE_INVALID;
        if (!producer.is_valid() || !mesh.is_valid() || !scene.valid() ||
            !add_shadow_receiver(scene, mesh, producer, "ShadowSmokeRedReceiver", -0.5, {1, 0, 0, 0.5f},
                                 &static_receiver) ||
            !add_shadow_receiver(scene, mesh, producer, "ShadowSmokeGreenReceiver", 0.5, {0, 1, 0, 1}) ||
            !source.publish(snapshot, {})) {
            std::fprintf(stderr, "Failed to create the ColorPass forward-shadow fixture\n");
            scene.destroy();
            return false;
        }
        tc_scene_set_ambient_srgb_color(scene.handle(), {1, 1, 1, 1}, 0.0f);
        tc_scene_set_shadow_settings(scene.handle(), TC_SHADOW_METHOD_HARD, 0.0f, 0.0f);

        auto& device = render.device();
        tgfx::TextureDesc depth_desc;
        depth_desc.width = kWidth;
        depth_desc.height = kHeight;
        depth_desc.format = tgfx::PixelFormat::D32F;
        depth_desc.usage = tgfx::TextureUsage::DepthStencilAttachment | tgfx::TextureUsage::Sampled;
        const auto depth = device.create_texture(depth_desc);
        if (!depth) {
            std::fprintf(stderr, "Failed to create the ColorPass shadow map\n");
            scene.destroy();
            return false;
        }

        termin::Light light;
        light.type = termin::LightType::Directional;
        light.direction = {0, 0, -1};
        light.color = {1, 1, 1};
        light.intensity = 2.0;
        light.shadows.enabled = true;
        std::array lights{light};
        termin::SceneRenderServices services(scene);
        services.lights = lights;
        termin::RenderExecutionCapabilities capabilities;
        capabilities.add(services);

        termin::ShadowMapArrayResource maps;
        termin::ColorPassConfig config;
        config.environment_res.clear();
        termin::ColorPass pass(config);
        termin::ExecuteContext context;
        context.ctx2 = &render;
        context.render_item_snapshot = &snapshot;
        context.tex2_writes.emplace(config.output_res, target);
        context.frame_graph_resources.emplace(config.shadow_res, &maps);
        context.render_rect = {0, 0, kWidth, kHeight};
        context.view.primary.emplace().position = {0, 0, 3};
        context.capabilities = &capabilities;

        const termin::LinearColor clear_color{0, 0, 0, 1};
        tgfx::ShaderHandle atlas_fragment{};
        const auto render_scene = [&](const char* label, bool shadowed, float map_clear_depth,
                                      float expected_red = 0.0f, float expected_green = 0.0f) {
            render.begin_frame();
            render.begin_pass(target, depth, &clear_color, map_clear_depth, true);
            render.end_pass();
            if (atlas_fragment) {
                render.begin_pass({}, depth, nullptr, map_clear_depth, true);
                render.set_viewport(0, 0, kWidth, kHeight);
                render.set_scissor(0, 0, kWidth / 2, kHeight);
                render.set_depth_test(true);
                render.set_depth_write(true);
                render.set_depth_func(tgfx::CompareOp::Less);
                render.set_cull(tgfx::CullMode::None);
                render.bind_shader(render.fsq_vertex_shader(), atlas_fragment);
                render.draw_fullscreen_quad();
                render.end_pass();
            }
            pass.execute(context);
            render.end_frame();
            device.wait_idle();
            float left[4] = {};
            float right[4] = {};
            const auto read = device.read_pixel_rgba8(target, kWidth / 4, kHeight / 2, left) &&
                              device.read_pixel_rgba8(target, kWidth * 3 / 4, kHeight / 2, right);
            print_pixel(label, left);
            print_pixel(label, right);
            if (!read || pass.entity_names.size() != 2) {
                return false;
            }
            if (services.lights.empty()) {
                return std::abs(left[0] - expected_red) < 0.01f &&
                       std::abs(right[1] - expected_green) < 0.01f &&
                       std::abs(left[2] - 0.08f) < 0.01f && std::abs(right[2] - 0.08f) < 0.01f;
            }
            if (shadowed) {
                return left[0] < 0.01f && left[1] < 0.01f && std::abs(left[2] - 0.08f) < 0.01f &&
                       right[0] < 0.01f && right[1] < 0.01f && std::abs(right[2] - 0.08f) < 0.01f;
            }
            return left[0] > 0.35f && left[1] < 0.20f && left[2] > 0.06f && left[2] < 0.25f &&
                   right[1] > 0.35f && right[0] < 0.20f && right[2] > 0.06f && right[2] < 0.25f;
        };
        const bool no_maps = render_scene("forward zero maps", false, 1.0f);
        maps.add_entry({depth, kWidth, kHeight, termin::Mat44f::identity(), 0, 0, 0.0f, 1.0f});
        const bool one_map_lit = render_scene("forward one map lit", false, 0.75f);
        const bool one_map_shadowed = render_scene("forward one map shadowed", true, 0.25f);
        // Receiver depth 0.5, map depth 0.25, split length 1. Each small
        // bias is insufficient alone, but their sum must lift the shadow.
        const auto check_bias = [&](float scene_bias, float light_bias, bool shadowed) {
            tc_scene_set_shadow_settings(scene.handle(), TC_SHADOW_METHOD_HARD, 0.0f, scene_bias);
            lights[0].shadows.bias = light_bias;
            return render_scene("forward receiver bias", shadowed, 0.25f);
        };
        const bool bias_ok = check_bias(0, 0.3f, false) && check_bias(0.3f, 0, false) &&
                             check_bias(0, 0.15f, true) && check_bias(0.15f, 0, true) &&
                             check_bias(0.15f, 0.15f, false);
        tc_scene_set_shadow_settings(scene.handle(), TC_SHADOW_METHOD_HARD, 0.0f, 0.0f);
        lights[0].position = {0, 0, 10};
        lights[0].attenuation = {1, 0, 0};
        lights[0].shadows.bias = 0;
        lights[0].type = termin::LightType::Spot;
        maps.clear();
        maps.add_entry({depth, kWidth, kHeight, termin::Mat44f::identity(), 0, 0, 0.1f, 20.0f});
        const bool spot_ok = render_scene("forward spot blocked", true, 0.25f) &&
                             render_scene("forward spot lit", false, 0.75f);
        lights[0].type = termin::LightType::Point;
        const bool incomplete_dark = render_scene("forward incomplete point", true, 0.25f);
        for (int face = 1; face < 6; ++face)
            maps.add_entry({depth, kWidth, kHeight, termin::Mat44f::identity(), 0, face, 0.1f, 20.0f});
        const bool point_ok = render_scene("forward point blocked", true, 0.25f) &&
                              render_scene("forward point lit", false, 0.75f);
        bool clustered_ok = true;
        if (device.backend_type() == tgfx::BackendType::Vulkan) {
            // Light 39 is the only contributor. Verify both the high mask
            // word and the link to its six maps after the list is reordered.
            std::vector<termin::Light> many(40, lights[0]);
            for (size_t i = 0; i < many.size(); ++i) {
                many[i].stable_id = 40 - i;
                if (i) {
                    many[i].shadows.enabled = false;
                    many[i].intensity = 0;
                }
            }
            termin::ViewLightHistory history;
            auto plan = termin::plan_view_lighting(many, context.view, true, 16, history);
            services.lights = plan.lights;
            services.view_lighting = &plan;
            for (int face = 0; face < 6; ++face) maps[face].light_index = 39;
            clustered_ok = render_scene("forward high index shadow", true, 0.25f) &&
                           render_scene("forward high index visible", false, 0.75f);
            const auto shader = termin::TcShaderRead::read(tgfx::register_builtin_shader_from_catalog("termin-engine-shadow"));
            if (!shader || !termin::tc_shader_ensure_tgfx2(shader.get(), &device, nullptr, &atlas_fragment) ||
                !atlas_fragment) return false;
            maps.clear();
            for (int i = 0; i < 66; ++i)
                maps.add_entry({depth, 2, 2, termin::Mat44f::identity(), i / 6, i % 6, 0.1f, 20.f,
                                2 * (i % 32), 2 * (i / 32), 64, 64});
            for (int face = 0; face < 6; ++face)
                maps.add_entry({depth, 8, 8, termin::Mat44f::identity(), 39, face, 0.1f, 20.f, 24, 8 + face * 8, 64, 64});
            tc_scene_set_shadow_settings(scene.handle(), TC_SHADOW_METHOD_PCF, 4.0f, 0.0f);
            clustered_ok &= render_scene("forward atlas edge blocked", true, 0.75f);
            for (int i = 66; i < 72; ++i) maps[i].atlas_x = 32;
            clustered_ok &= render_scene("forward atlas edge visible", false, 0.75f);
            atlas_fragment = {};
            tc_scene_set_shadow_settings(scene.handle(), TC_SHADOW_METHOD_HARD, 0.0f, 0.0f);
            plan.clusters.words.fill(0);
            clustered_ok &= render_scene("forward masked out", true, 0.75f);
            services.view_lighting = nullptr;
        }
        lights[0] = light;
        maps.clear();
        services.lights = {};
        tc_scene_set_ambient_srgb_color(scene.handle(), {1, 1, 1, 1}, 0.5f);
        ThinWallProbes wall;
        const auto check_wall = [&](const char* label, float wall_z, float red, float green) {
            const auto probes = wall.field(0.5f, wall_z);
            return tc_scene_set_sky_visibility(scene.handle(), &probes) && source.publish(snapshot, {}) &&
                   render_scene(label, false, 1.0f, red, green);
        };
        // The red receiver has AO = 0.5, the green receiver has AO = 1.
        constexpr float left_x = (kWidth / 4 + 0.5f) / kWidth;
        const bool wall_ok = check_wall("forward dark side", 0.48f, 0, 0) &&
                             check_wall("forward lit side", 0.52f, 0.5f * (0.5f + 0.5f * left_x), 0.75f);
        LocalWallProbes local_wall;
        bool volume_ok = true;
        for (bool lit : {false, true}) {
            for (float t : {0.0f, 0.25f, 0.5f, 1.0f}) {
                const auto probes = local_wall.field(0.5f, t, lit);
                const float base = t * t * (3 - 2 * t);
                const float local = lit ? 1 - base : 0;
                const float red = 0.5f * (base * 0.125f + local * (0.5f + 0.5f * left_x));
                const float green = base * 0.5f + local * 0.75f;
                volume_ok &= tc_scene_set_sky_visibility(scene.handle(), &probes) && source.publish(snapshot, {}) &&
                             render_scene("forward local volume", false, 1.0f, red, green);
            }
        }
        BiasRampProbes ramp;
        bool ramp_ok = true;
        for (float z : {0.498f, 0.502f}) {
            const auto probes = ramp.field(0.5f, z);
            ramp_ok = ramp_ok && tc_scene_set_sky_visibility(scene.handle(), &probes) &&
                      source.publish(snapshot, {}) && render_scene("forward bias ramp", false, 1.0f, 0.30f, 0.60f);
        }

        // The sky is closed at x <= 0 and opens linearly towards x = 1.
        constexpr float green_sky = (kWidth * 3 / 4 + 0.5f) / kWidth - 0.5f;
        std::array<uint8_t, 12> visibility{0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255};
        tc_sky_visibility field{visibility.data(), 3, 2, 2, {-1, -0.5f, 0}, 1.0f, 0, nullptr, nullptr};
        const bool sky_ok = tc_scene_set_sky_visibility(scene.handle(), &field) && source.publish(snapshot, {}) &&
                            render_scene("forward sky and emission", false, 1.0f, 0, green_sky);
        std::array<float, 36> indirect{};
        for (size_t i = 0; i < visibility.size(); ++i) {
            indirect[i * 3] = 0.25f;
            indirect[i * 3 + 1] = 0.375f;
            indirect[i * 3 + 2] = 2.0f;
        }
        field.indirect = indirect.data();
        const bool indirect_ok =
            tc_scene_set_sky_visibility(scene.handle(), &field) && source.publish(snapshot, {}) &&
            render_scene("forward sky, indirect and emission", false, 1.0f, 0.125f, green_sky + 0.375f);
        std::array<float, 12 * 12> sh{};
        for (size_t i = 0; i < visibility.size(); ++i) {
            sh[i * 12] = 0.375f;
            sh[i * 12 + 1] = 0.25f;
            sh[i * 12 + 3] = -1.0f;
            sh[i * 12 + 7] = 0.875f;
            sh[i * 12 + 9] = 0.125f;
            sh[i * 12 + 10] = -0.125f;
        }
        field.indirect = nullptr;
        field.sh = sh.data();
        constexpr float green_sh = green_sky + 0.125f;
        const bool directional_ok = tc_scene_set_sky_visibility(scene.handle(), &field) && source.publish(snapshot, {}) &&
                                    render_scene("forward sky, SH and emission", false, 1.0f, 0.25f, green_sh);

        // The red and green receivers share one source mesh and evaluator.
        // Only red has atlas UVs. Red samples the last texel (R = 0, G = 1.25)
        // with AO = 0.5, while green continues to use the sky and SH probes.
        constexpr std::array<float, 16> atlas{1, 0, 0, 0,  1, 0, 0, 0,  1, 0, 0, 0,  0, 1.25f, 8, 2};
        std::array<float, 12> uvs{};
        uvs.fill(0.75f);
        const tc_lightmap_binding binding{tc_entity_uuid(static_receiver), uvs.data(), 6};
        for (size_t i = 0; i < visibility.size(); i += 3)
            visibility[i] = 255; // Nonzero sky on red makes double lighting visible.
        field.lightmap = atlas.data();
        field.lightmap_width = field.lightmap_height = 2;
        const bool lightmap_ok = tc_scene_set_sky_visibility_with_lightmaps(scene.handle(), &field, &binding, 1) &&
                                 source.publish(snapshot, {}) &&
                                 render_scene("forward lightmap and dynamic SH", false, 1.0f, 0.625f, green_sh);
        // The red receiver uses a lightmap. Green samples the probes.
        // Overlapping contacts must not multiply. Moving one foot to the
        // next step restores the old pixel and leaves emission unchanged.
        termin::ViewLighting contact_plan;
        services.view_lighting = &contact_plan;
        auto at_feet = [&](double left_height, double right_height, float red, float green) {
            termin::ContactShadowCollector contacts(context.view);
            const double x = 1.0 / kWidth;
            contacts.add({-0.5 + x, -0.1, left_height}, {-0.5 + x, 0.1, left_height}, 0.18);
            contacts.add({-0.5 + x, -0.05, left_height}, {-0.5 + x, 0.05, left_height}, 0.16);
            contacts.add({0.5 + x, -0.1, right_height}, {0.5 + x, 0.1, right_height}, 0.18);
            contacts.finish(contact_plan.contacts);
            return render_scene("forward foot contact", false, 1.0f, red, green);
        };
        const bool contact_ok = at_feet(0.5, 0.68, 0.625f * 0.38f, green_sh) &&
                                at_feet(0.575, 0.5, 0.625f * 0.69f, green_sh * 0.38f) &&
                                at_feet(0.68, 0.4, 0.625f, green_sh) &&
                                at_feet(0.5, 0.68, 0.625f * 0.38f, green_sh);
        services.view_lighting = nullptr;
        bool packaged_lightmap = false;
        bool packaged_probes = false;
        pass.collect_scene_shader_usages(scene.handle(), [&](termin::TcShader shader) {
            if (shader.fragment_source().find("#define TERMIN_LIGHTMAPPED 1") != std::string::npos)
                packaged_lightmap = true;
            else
                packaged_probes = true;
        });
        for (size_t i = 0; i < visibility.size(); i += 3)
            visibility[i] = 0;
        field.lightmap = nullptr;
        field.lightmap_width = field.lightmap_height = 0;
        const bool removed = tc_scene_set_sky_visibility(scene.handle(), &field) &&
                             render_scene("retained forward lightmap", false, 1.0f, 0.625f, green_sh) &&
                             source.publish(snapshot, {}) &&
                             render_scene("forward after lightmap removal", false, 1.0f, 0.25f, green_sh);
        // The current resource now contains a degenerate triangle with no
        // normal or UV data. The already collected frame must still plan and
        // draw the two original receivers, including their original layout.
        const auto layout = tc_vertex_layout_pos();
        const uint32_t indices[] = {0, 1, 2};
        const bool captured_frame_ok =
            tc_mesh_set_data(mesh.handle, nullptr, 3, &layout, indices, 3, nullptr) &&
            render_scene("forward after mesh replacement", false, 1.0f, 0.25f, green_sh) &&
            source.publish(snapshot, {}) && snapshot.item_count() == 2 &&
            snapshot.item(0)->payload.mesh.geometry && snapshot.item(0)->payload.mesh.geometry->vertex_count == 3;
        pass.destroy();
        device.destroy(depth);
        scene.destroy();
        return no_maps && one_map_lit && one_map_shadowed && bias_ok && spot_ok && incomplete_dark && point_ok && clustered_ok &&
               wall_ok && volume_ok && ramp_ok && sky_ok && indirect_ok &&
               directional_ok && lightmap_ok && contact_ok && packaged_lightmap && packaged_probes && removed && captured_frame_ok;
    }

    termin::TcSceneRef create_scene(const termin::TcMesh& mesh, const termin::TcMaterial& material) {
        termin::MeshComponent::register_type();
        termin::MeshRenderer::register_type();
        if (!tc_component_registry_has("MeshComponent") || !tc_component_registry_has("MeshRenderer")) {
            std::fprintf(stderr, "Failed to register ColorPass test components\n");
            return {};
        }

        termin::TcSceneRef scene = termin::TcSceneRef::create("color-pass-pixel-smoke");
        termin::Entity entity = scene.create_entity("ColorPassSmokeCube");
        if (!entity.valid()) {
            return {};
        }

        auto* mesh_component = new termin::MeshComponent();
        mesh_component->set_mesh(mesh);
        entity.add_component(mesh_component);

        auto* renderer = new termin::MeshRenderer();
        renderer->set_material(material);
        entity.add_component(renderer);

        termin::Entity camera_entity = scene.create_entity("ColorPassNamedCamera");
        if (!camera_entity.valid()) {
            return {};
        }
        const double camera_position[] = {0.0, -4.0, 0.0};
        camera_entity.set_local_position(camera_position);
        auto* camera = new termin::CameraComponent();
        camera_entity.add_component(camera);

        return scene;
    }

    bool verify_pipeline_clears(tgfx::GraphicsHost& host, tgfx::TextureHandle output) {
        auto scene = termin::TcSceneRef::create("color-pass-empty-scene");
        termin::TcSceneRenderItemSource item_source(scene.handle());
        termin::RenderItemSnapshot snapshot;
        if (!scene.valid() || !item_source.publish(snapshot, {})) {
            std::fprintf(stderr, "Failed to publish empty scene for the pipeline clear check\n");
            scene.destroy();
            return false;
        }
        const termin::SceneRenderServices scene_services(scene);
        termin::RenderExecutionCapabilities capabilities;
        capabilities.add(scene_services);

        termin::RenderTargetContext target;
        target.name = "ColorPassClearTarget";
        target.render_rect = {0, 0, kWidth, kHeight};
        target.view.primary.emplace();
        target.output_color.texture = output;
        tgfx::TextureDesc depth_desc;
        depth_desc.width = kWidth;
        depth_desc.height = kHeight;
        depth_desc.format = tgfx::PixelFormat::D32F;
        depth_desc.usage = tgfx::TextureUsage::DepthStencilAttachment | tgfx::TextureUsage::CopySrc;
        target.output_depth_tex = host.device().create_texture(depth_desc);
        if (!target.output_depth_tex) {
            std::fprintf(stderr, "Failed to create pipeline depth attachment\n");
            scene.destroy();
            return false;
        }
        target.output_depth_format = depth_desc.format;
        target.clear_depth_enabled = true;
        target.clear_depth = 0.25f;
        termin::RenderExecution execution;
        execution.targets.emplace(target.name, termin::RenderExecutionTarget{&target, &snapshot, &capabilities});
        termin::RenderEngine engine;
        engine.set_graphics_host(host);

        struct ClearCase {
            termin::LinearColor background;
            bool pass_clears_depth;
            termin::ColorContent export_content;
            termin::LinearColor expected_pixel;
        };
        const termin::LinearColor background_color{0.125f, 0.25f, 0.5f, 1.0f};
        const termin::LinearColor black{0.0f, 0.0f, 0.0f, 1.0f};
        const ClearCase cases[] = {
            {background_color, false, termin::ColorContent::DisplayLinear, background_color},
            {black, true, termin::ColorContent::DisplayLinear, black},
            // The pipeline publishes sRGB codes in a linear UNorm attachment.
            {{0.5f, 0.5f, 0.5f, 1.0f}, false, termin::ColorContent::DisplaySRGB,
             termin::srgb_to_linear(termin::SrgbColor{0.5f, 0.5f, 0.5f, 1.0f})},
        };
        bool ok = true;
        for (const auto& [background, pass_clears_depth, export_content, expected_pixel] : cases) {
            termin::RenderPipeline pipeline("color-pass-pipeline-clear");
            pipeline.cache().fbo_compositions.emplace("empty", termin::FboComposition{"RT_COLOR", "RT_DEPTH"});
            termin::ResourceSpec spec("empty");
            spec.format = "render_target";
            spec.clear_color = background;
            pipeline.add_spec(spec);

            termin::ColorPassConfig config;
            config.clear_depth = pass_clears_depth;
            config.shadow_res.clear();
            config.environment_res.clear();
            pipeline.add_pass((new termin::ColorPass(config))->tc_pass_ptr());
            pipeline.set_color_export(config.output_res, export_content);
            execution.pipeline = &pipeline;

            conflicting_color_clears = false;
            tc_log_set_callback(capture_color_clear_conflict);
            const bool executed = engine.execute_pipeline(execution);
            tc_log_set_callback(nullptr);
            if (!executed) {
                std::fprintf(stderr, "ColorPass pipeline execution failed\n");
                ok = false;
            }
            host.device().wait_idle();

            float pixel[4] = {};
            float depth = 0.0f;
            const float expected_depth = pass_clears_depth ? 1.0f : target.clear_depth;
            if (!host.device().read_pixel_depth_float(target.output_depth_tex, 0, 0, &depth) || depth != expected_depth) {
                std::fprintf(stderr, "ColorPass pipeline depth was %g, expected %g\n", depth, expected_depth);
                ok = false;
            }
            constexpr float tolerance = 1.0f / 255.0f;
            if (conflicting_color_clears || !host.device().read_pixel_rgba8(output, 0, 0, pixel) ||
                std::abs(pixel[0] - expected_pixel.r) > tolerance || std::abs(pixel[1] - expected_pixel.g) > tolerance ||
                std::abs(pixel[2] - expected_pixel.b) > tolerance || std::abs(pixel[3] - expected_pixel.a) > tolerance) {
                std::fprintf(stderr, "ColorPass pipeline clear failed for (%g %g %g %g), conflict=%d\n",
                             background.r, background.g, background.b, background.a, conflicting_color_clears);
                print_pixel("pipeline clear readback", pixel);
                ok = false;
            }
            pipeline.destroy();
        }
        host.device().destroy(target.output_depth_tex);
        scene.destroy();
        return ok;
    }

    int run_smoke(const char* argv0) {
        const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
        const ScopedTempDirectory artifact_root{
            std::filesystem::temp_directory_path() /
            ("termin-render-passes-color-pass-pixel-smoke-" + std::to_string(unique))};
        std::filesystem::remove_all(artifact_root.path);
        configure_shader_artifacts(argv0, artifact_root.path);

        termin::TcShader shader = create_color_shader();
        if (!shader.is_valid()) {
            std::fprintf(stderr, "Failed to create ColorPass smoke shader\n");
            return 1;
        }

        termin::TcMaterial material = create_color_material(shader);
        if (!material.is_valid()) {
            std::fprintf(stderr, "Failed to create ColorPass smoke material\n");
            return 1;
        }

        termin::TcMesh mesh(tc_primitive_unit_cube());
        if (!mesh.is_valid()) {
            std::fprintf(stderr, "Failed to create ColorPass smoke mesh\n");
            return 1;
        }

        termin::TcSceneRef scene = create_scene(mesh, material);
        if (!scene.valid()) {
            std::fprintf(stderr, "Failed to create ColorPass smoke scene\n");
            return 1;
        }

        std::unique_ptr<tgfx::GraphicsHost> host;
        try {
            host = tgfx::GraphicsHost::create_isolated(tgfx::BackendType::Vulkan);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "Failed to create Vulkan device: %s\n", e.what());
            return 1;
        }
        auto* device = &host->device();

        tgfx::TextureDesc target_desc;
        target_desc.width = kWidth;
        target_desc.height = kHeight;
        target_desc.format = tgfx::PixelFormat::RGBA8_UNorm;
        target_desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopySrc | tgfx::TextureUsage::CopyDst;
        tgfx::TextureHandle target = device->create_texture(target_desc);
        if (!target) {
            std::fprintf(stderr, "Failed to create output texture\n");
            return 1;
        }

        tgfx::PipelineCache cache(*device);
        tgfx::RenderContext2 render_ctx(*device, cache);
        termin::ColorPassConfig pass_config;
        pass_config.input_res = "empty";
        pass_config.output_res = "color";
        pass_config.shadow_res = "";
        pass_config.phase_mark = "opaque";
        pass_config.pass_name = "ColorPassPixelSmoke";
        pass_config.camera_name = "ColorPassNamedCamera";
        termin::ColorPass pass(pass_config);

        termin::RenderItemSnapshot render_item_snapshot;
        termin::TcSceneRenderItemSource item_source(scene.handle());
        termin::RenderItemSourceRequest source_request{};
        source_request.debug_name = "ColorPassPixelSmoke";
        if (!item_source.publish(render_item_snapshot, source_request)) {
            std::fprintf(stderr, "Failed to publish ColorPass RenderItem snapshot\n");
            return 1;
        }
        // Remove the only authored phase after publishing. Both execution
        // paths below must still draw its original shader and uniform color.
        auto replacement = termin::TcMaterial::create("EmptyReplacement");
        if (!replacement.is_valid() || !material.replace_content(replacement, material.version()) ||
            material.phase_count() != 0 || render_item_snapshot.storage().material_versions().size() != 1) {
            std::fprintf(stderr, "Failed to replace the material after ColorPass collection\n");
            return 1;
        }
        termin::ExecuteContext exec_ctx;
        exec_ctx.render_item_snapshot = &render_item_snapshot;
        exec_ctx.ctx2 = &render_ctx;
        exec_ctx.tex2_writes.emplace("color", target);
        exec_ctx.render_rect = {0, 0, static_cast<int>(kWidth), static_cast<int>(kHeight)};
        const termin::SceneRenderServices scene_services(scene);
        termin::RenderExecutionCapabilities capabilities;
        capabilities.add(scene_services);
        exec_ctx.capabilities = &capabilities;

        const termin::LinearColor clear_color{0.02f, 0.03f, 0.04f, 1.0f};
        render_ctx.begin_frame();
        render_ctx.begin_pass(target, {}, &clear_color, 1.0f, false);
        render_ctx.end_pass();

        captured_environment_lighting_error.clear();
        tc_log_set_callback(capture_environment_lighting_error);
        pass.execute(exec_ctx);
        tc_log_set_callback(nullptr);
        const bool named_camera_reached_draw_collection =
            pass.entity_names.size() == 1 && pass.entity_names[0] == "ColorPassSmokeCube";

        termin::ColorPassConfig missing_camera_config = pass_config;
        missing_camera_config.camera_name = "MissingColorPassCamera";
        termin::ColorPass missing_camera_pass(missing_camera_config);
        missing_camera_pass.execute(exec_ctx);
        const bool missing_camera_skipped = missing_camera_pass.entity_names.empty();
        missing_camera_pass.destroy();

        termin::ColorPassExecuteData pass_data;
        pass_data.rect = exec_ctx.render_rect;
        pass_data.scene = scene.handle();
        pass_data.view = termin::Mat44f::identity();
        pass_data.projection = termin::Mat44f::identity();
        pass_data.camera_position = termin::Vec3{0.0, 0.0, 1.0};
        pass_data.ambient_color = termin::Vec3{1.0, 1.0, 1.0};
        pass_data.ambient_intensity = 0.0f;
        pass.execute_with_data(exec_ctx, pass_data);

        render_ctx.end_frame();
        device->wait_idle();

        float center[4] = {};
        float corner[4] = {};
        const bool read_ok =
            device->read_pixel_rgba8(target, static_cast<int>(kWidth / 2), static_cast<int>(kHeight / 2), center) &&
            device->read_pixel_rgba8(target, 0, 0, corner);

        print_pixel("center", center);
        print_pixel("top-left", corner);

        const size_t pipeline_cache_size = cache.size();
        const bool entity_seen = pass.entity_names.size() == 1 && pass.entity_names[0] == "ColorPassSmokeCube";
        const bool pass_ok = read_ok && matches_material_color(center) && matches_clear_color(corner) &&
                             pipeline_cache_size >= 1 && entity_seen && named_camera_reached_draw_collection &&
                             missing_camera_skipped && captured_environment_lighting_error.empty();

        pass.destroy();
        const bool pipeline_clear_ok = verify_pipeline_clears(*host, target);
        const bool forward_shadows_ok = verify_forward_shadows(render_ctx, target);
        device->destroy(target);

        if (!pass_ok) {
            std::fprintf(stderr,
                         "ColorPass pixel smoke failed: read_ok=%s cache_size=%zu entity_seen=%s named_camera=%s "
                         "missing_camera=%s environment_error=%s\n",
                         read_ok ? "true" : "false",
                         pipeline_cache_size,
                         entity_seen ? "true" : "false",
                         named_camera_reached_draw_collection ? "true" : "false",
                         missing_camera_skipped ? "true" : "false",
                         captured_environment_lighting_error.empty() ? "false" : "true");
            return 1;
        }

        if (!forward_shadows_ok) {
            std::fprintf(stderr, "ColorPass forward-shadow readback failed\n");
        }
        return pipeline_clear_ok && forward_shadows_ok ? 0 : 1;
    }

} // namespace

int main(int argc, char** argv) {
    std::printf("--- termin-render-passes ColorPass pixel smoke ---\n");

    if (!tgfx::backend_is_compiled(tgfx::BackendType::Vulkan)) {
        std::printf("Vulkan backend not compiled, skipping test\n");
        return 0;
    }

    tc_mesh_init();
    tc_shader_init();
    tc_material_init();
    tc_surface_contract_registry_clear();
    if (!tc_surface_contract_registry_register_builtins()) {
        std::fprintf(stderr, "Failed to register built-in surface contracts\n");
        return 1;
    }
    tc_scene_ext_registry_init();
    tc_scene_render_state_extension_init();
    tc_scene_pool_init();
    termin::register_builtin_scene_component_types();

    const int result = run_smoke(argc > 0 ? argv[0] : nullptr);

    tc_scene_pool_shutdown();
    tc_baked_lighting_shutdown();
    tc_scene_ext_registry_shutdown();
    tc_surface_contract_registry_clear();
    tc_material_shutdown();
    tc_shader_shutdown();
    tc_mesh_shutdown();
    return result;
}

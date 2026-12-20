#include <components/mesh_component.hpp>
#include <termin/bootstrap/bootstrap.hpp>
#include <termin/engine/engine_core.hpp>
#include <termin/lighting/light.hpp>
#include <termin/materials/surface_contract_registry.h>
#include <termin/render/color_pass.hpp>
#include <termin/render/frame_graph_capture.hpp>
#include <termin/render/graph_compiler.hpp>
#include <termin/render/mesh_renderer.hpp>
#include <termin/render/scene_render_execution.hpp>
#include <termin/render/standard_gbuffer_pass.hpp>
#include <termin/render/tc_pipeline_template.hpp>
#include <termin/tc_scene.hpp>
#include <tgfx/tgfx_shader_handle.hpp>
#include <tgfx2/device_factory.hpp>
#include <tgfx2/graphics_host.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

extern "C" {
#include <core/tc_scene_render_state.h>
#include <tgfx/resources/tc_primitive_mesh.h>
}

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

    constexpr int width = 96;
    constexpr int height = 64;

    void require(bool condition, const char* message) {
        if (!condition)
            throw std::runtime_error(message);
    }

    termin::TcShader
    make_shader(const char* name, const char* body, const tc_shader_surface_producer_desc* surface = nullptr) {
        constexpr const char* vertex = R"slang(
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
struct DrawData { column_major float4x4 u_model; };
[[TerminScope("frame")]] ConstantBuffer<PerFrame> per_frame;
[[TerminScope("draw")]] ConstantBuffer<DrawData> draw_data;

[shader("vertex")]
float4 vs_main(float3 position : POSITION) : SV_Position {
    return termin_to_native_clip(mul(per_frame.u_view_projection,
        mul(draw_data.u_model, float4(position, 1.0))));
}
)slang";
        termin::TcShaderCreateInfo info;
        info.sources.name = name;
        info.uuid = name;
        info.language = TC_SHADER_LANGUAGE_SLANG;
        info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
        info.sources.fragment = body;
        info.surface_producer = surface;
        if (surface) {
            info.sources.fragment_entry = surface->evaluator_entry;
        } else {
            info.sources.vertex = vertex;
            info.sources.vertex_entry = "vs_main";
            info.sources.fragment_entry = "fs_main";
        }
        return termin::TcShader::from_sources(info);
    }

    termin::TcShader make_pbr_shader() {
        constexpr const char* evaluator = R"slang(
struct FragmentInput {
    float4 screen_pos : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal_world : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float3 tangent_world : TEXCOORD3;
    float3 bitangent_world : TEXCOORD4;
    float tbn_valid : TEXCOORD5;
};

TerminStandardSurfaceV1 evaluate_standard_surface(FragmentInput input) {
    TerminStandardSurfaceV1 surface;
    surface.base_color = float3(0.75, 0.06, 0.02);
    surface.normal_world = input.normal_world;
    surface.metallic = 0.0;
    surface.perceptual_roughness = 0.5;
    surface.occlusion = 1.0;
    surface.emission = float3(0.0, 0.0, 0.0);
    surface.opacity = 1.0;
    return surface;
}
)slang";
        tc_shader_fragment_input input{};
        std::snprintf(input.semantic, sizeof(input.semantic), "%s", "normal_world");
        input.type = TC_SHADER_CONTRACT_VALUE_FLOAT3;
        const tc_shader_surface_producer_desc surface = {
            TC_SHADER_SURFACE_PRODUCER_SCHEMA_VERSION,
            TC_STANDARD_PBR_SURFACE_CONTRACT_ID,
            TC_STANDARD_PBR_SURFACE_CONTRACT_VERSION,
            "TerminStandardSurfaceV1",
            "evaluate_standard_surface",
            evaluator,
            "termin-deferred-prototype-pixel-smoke:pbr",
            &input,
            1u,
            nullptr,
            0u,
        };
        return make_shader("deferred-prototype-smoke-pbr", evaluator, &surface);
    }

    termin::TcMesh make_quad() {
        struct Vertex {
            float position[3];
            float normal[3];
            float uv[2];
            float tangent[4];
        };
        const Vertex vertices[] = {
            {{-0.35f, -0.5f, 0.0f}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}},
            {{0.35f, -0.5f, 0.0f}, {0, 0, 1}, {1, 0}, {1, 0, 0, 1}},
            {{0.35f, 0.5f, 0.0f}, {0, 0, 1}, {1, 1}, {1, 0, 0, 1}},
            {{-0.35f, 0.5f, 0.0f}, {0, 0, 1}, {0, 1}, {1, 0, 0, 1}},
        };
        const uint32_t indices[]{0, 1, 2, 0, 2, 3};
        const auto layout = tc_vertex_layout_pos_normal_uv_tangent();
        termin::TcMeshCreateInfo info;
        info.name = "DeferredPrototypeSmokeQuad";
        info.uuid_hint = "deferred-prototype-smoke-quad";
        info.data = termin::TcMeshInterleavedDataView{vertices, 4, indices, 6, &layout};
        return termin::TcMesh::from_interleaved(info);
    }

    termin::TcMaterial
    make_material(const char* name, const termin::TcShader& shader, bool transparent = false, int32_t priority = 0) {
        require(shader.is_valid(), "could not create fixture shader");
        auto material = termin::TcMaterial::create(name, name);
        auto draft = material.edit();
        auto* phase =
            draft ? draft.add_phase(shader.handle, transparent ? "transparent" : "opaque", priority)
                                : nullptr;
        require(phase != nullptr, "could not create fixture material phase");
        phase->state = transparent ? tc_render_state_transparent() : tc_render_state_opaque();
        phase->state.cull = 0;
        require(draft.commit(), "could not publish fixture material");
        return material;
    }

    void add_quad(termin::TcSceneRef scene,
                  const char* name,
                  const termin::TcMesh& mesh,
                  const termin::TcMaterial& material,
                  double x,
                  double y,
                  double z,
                  double height_scale = 1.0) {
        auto entity = scene.create_entity(name);
        require(entity.valid(), "could not create fixture entity");
        const double position[]{x, y, z};
        const double scale[]{1.0, height_scale, 1.0};
        entity.set_local_position(position);
        entity.set_local_scale(scale);
        auto* mesh_component = new termin::MeshComponent();
        mesh_component->set_mesh(mesh);
        entity.add_component(mesh_component);
        auto* renderer = new termin::MeshRenderer();
        renderer->cast_shadow = false;
        renderer->set_material(material);
        entity.add_component(renderer);
    }

    struct PipelineDeleter {
        void operator()(termin::RenderPipeline* pipeline) const {
            pipeline->destroy();
            delete pipeline;
        }
    };

    using Pipeline = std::unique_ptr<termin::RenderPipeline, PipelineDeleter>;

    std::array<float, 4> read_pixel(tgfx::IRenderDevice& device, tgfx::TextureHandle texture, int x, int y) {
        std::array<float, 4> result{};
        require(device.read_pixel_rgba8(texture, x, y, result.data()), "could not read output pixel");
        return result;
    }

    void check_output(const char* pipeline, tgfx::IRenderDevice& device, tgfx::TextureHandle output) {
        const auto left = read_pixel(device, output, width / 4, height / 2);
        const auto right = read_pixel(device, output, 3 * width / 4, height / 2);
        const auto transparent_front = read_pixel(device, output, width / 4, 3 * height / 8);
        const auto transparent_behind = read_pixel(device, output, 3 * width / 4, 3 * height / 8);
        const auto sky = read_pixel(device, output, width / 2, 4);
        std::printf("%s left=%.3f %.3f %.3f right=%.3f %.3f %.3f, transparency front B=%.3f behind B=%.3f, "
                    "sky=%.3f %.3f %.3f\n",
                    pipeline,
                    left[0],
                    left[1],
                    left[2],
                    right[0],
                    right[1],
                    right[2],
                    transparent_front[2],
                    transparent_behind[2],
                    sky[0],
                    sky[1],
                    sky[2]);
        require(left[0] > 0.4f && left[0] > left[1] + 0.3f,
                "deferred surface in front must occlude the forward material");
        require(right[1] > 0.4f && right[1] > right[0] + 0.3f,
                "forward material in front must occlude the deferred surface");
        require(transparent_front[2] > left[2] + 0.15f && transparent_front[0] + 0.1f < left[0],
                "transparent foreground must blend over the opaque surface");
        require(std::abs(transparent_behind[2] - right[2]) < 0.03f,
                "opaque depth must occlude a transparent surface behind it");
        require(sky[2] > 0.1f && sky[2] > sky[0] + 0.05f, "uncovered output must retain the sky background");

        const auto check_transparent_blend = [&](int y, bool red_last, const char* message) {
            const auto pixel = read_pixel(device, output, width / 2, y);
            std::printf("%s: sample y=%d, R=%.3f B=%.3f\n", pipeline, y, pixel[0], pixel[2]);
            const float color_difference = red_last ? pixel[0] - pixel[2] : pixel[2] - pixel[0];
            require(color_difference > 0.05f, message);
        };
        check_transparent_blend(5 * height / 16, true, "far blue must blend before near red");
        check_transparent_blend(7 * height / 16, false, "far red must blend before near blue");
        check_transparent_blend(9 * height / 16, true, "equal-distance draws must keep item order across shaders");
        check_transparent_blend(11 * height / 16, true, "material priority must take precedence over distance");
    }

    void run(tgfx::GraphicsHost& host) {
        termin::RenderEngine renderer;
        renderer.set_graphics_host(host);
        termin::EngineCore core;
        core.rendering_manager.set_render_engine(&renderer);
        Pipeline forward(new termin::RenderPipeline(core.rendering_manager.create_pipeline("Default")));
        require(forward->is_valid(), "could not instantiate Default");
        std::ifstream asset(TERMIN_DEFERRED_PROTOTYPE_ASSET);
        require(asset.good(), "could not open DeferredPrototype.pipeline");
        const std::string source(std::istreambuf_iterator<char>{asset}, {});
        const auto authored = termin::TcPipelineTemplate::declare("deferred-prototype-smoke-authored",
                                                                  "DeferredPrototype");
        Pipeline compiled(tc::compile_graph(source, authored));
        require(compiled && compiled->is_valid(), "could not compile DeferredPrototype");
        const size_t payload_size = tc_pipeline_template_serialize(authored.get(), nullptr, 0);
        require(payload_size > 0, "could not size DeferredPrototype template payload");
        std::vector<uint8_t> payload(payload_size);
        require(tc_pipeline_template_serialize(authored.get(), payload.data(), payload.size()) == payload_size,
                "could not serialize DeferredPrototype template");
        compiled.reset();

        const termin::TcPipelineTemplate packaged(tc_pipeline_template_deserialize(
            "deferred-prototype-smoke-packaged", payload.data(), payload.size()));
        require(packaged.is_valid(), "could not load packaged DeferredPrototype template");
        Pipeline deferred(new termin::RenderPipeline(core.rendering_manager.create_pipeline(packaged.uuid())));
        require(deferred->is_valid(), "could not instantiate packaged DeferredPrototype by UUID");

        const termin::StandardGBufferPass* gbuffer = nullptr;
        const termin::ColorPass* forward_opaque = nullptr;
        for (size_t i = 0; i < deferred->pass_count(); ++i) {
            const auto* pass = termin::CxxFramePass::from_tc(deferred->get_pass_at(i));
            if (const auto* candidate = dynamic_cast<const termin::StandardGBufferPass*>(pass))
                gbuffer = candidate;
            if (const auto* candidate = dynamic_cast<const termin::ColorPass*>(pass);
                candidate && candidate->final_color_only)
                forward_opaque = candidate;
        }
        require(gbuffer && forward_opaque, "packaged graph must contain G-buffer and filtered forward pass");

        const auto mesh = make_quad();
        require(mesh.is_valid(), "could not create fixture mesh");
        const auto pbr = make_material("deferred-smoke-red", make_pbr_shader());
        const auto final = make_material("deferred-smoke-green", make_shader("deferred-smoke-green-shader", R"slang(
[shader("fragment")]
float4 fs_main() : SV_Target0 { return float4(0.02, 0.8, 0.02, 1.0); }
)slang"));
        const auto transparent_red_shader = make_shader("deferred-smoke-transparent-red-shader", R"slang(
[shader("fragment")]
float4 fs_main() : SV_Target0 { return float4(0.8, 0.02, 0.02, 0.5); }
)slang");
        const auto transparent_red = make_material("deferred-smoke-transparent-red", transparent_red_shader, true);
        const auto transparent_priority_red =
            make_material("deferred-smoke-transparent-priority-red", transparent_red_shader, true, 32768);
        const auto transparent = make_material("deferred-smoke-blue",
                                               make_shader("deferred-smoke-blue-shader", R"slang(
[shader("fragment")]
float4 fs_main() : SV_Target0 { return float4(0.02, 0.02, 0.8, 0.5); }
)slang"),
                                               true);
        const auto scene_handle =
            core.scene_manager.create_scene(termin::SceneKey("DeferredPrototypeSmoke", termin::SceneRole::Authoring));
        termin::TcSceneRef scene(scene_handle);
        require(scene.valid(), "could not create fixture scene");
        tc_scene_set_ambient_srgb_color(scene_handle, {1, 1, 1, 1}, 0.0f);
        tc_scene_set_skybox_type(scene_handle, TC_SKYBOX_SOLID);
        tc_scene_set_skybox_srgb_color(scene_handle, {0.15f, 0.27f, 0.55f, 1.0f});
        termin::Light sun;
        sun.direction = {0, 0, -1};
        sun.intensity = 3.0;
        std::vector<termin::Light> lights{sun};
        add_quad(scene, "PBR in front", mesh, pbr, -0.5, 0.0, 0.2);
        add_quad(scene, "PBR behind", mesh, pbr, 0.5, 0.0, 0.6);
        add_quad(scene, "Final color behind", mesh, final, -0.5, 0.0, 0.6);
        add_quad(scene, "Final color in front", mesh, final, 0.5, 0.0, 0.2);
        add_quad(scene, "Transparent in front", mesh, transparent, -0.5, -0.25, 0.1, 0.25);
        add_quad(scene, "Transparent behind", mesh, transparent, 0.5, -0.25, 0.4, 0.25);
        // Reverse the distance order between the first two pairs so a fixed shader order fails one of them.
        add_quad(scene, "Near red", mesh, transparent_red, 0.0, -0.375, 0.55, 0.2);
        add_quad(scene, "Far blue", mesh, transparent, 0.0, -0.375, 0.3, 0.2);
        add_quad(scene, "Near blue", mesh, transparent, 0.0, -0.125, 0.55, 0.2);
        add_quad(scene, "Far red", mesh, transparent_red, 0.0, -0.125, 0.3, 0.2);
        add_quad(scene, "Equal-distance blue", mesh, transparent, 0.0, 0.125, 0.4, 0.2);
        add_quad(scene, "Equal-distance red", mesh, transparent_red, 0.0, 0.125, 0.4, 0.2);
        add_quad(scene, "Priority blue", mesh, transparent, 0.0, 0.375, 0.55, 0.2);
        add_quad(scene, "Priority red", mesh, transparent_priority_red, 0.0, 0.375, 0.3, 0.2);

        auto& device = host.device();
        tgfx::TextureDesc color_desc;
        color_desc.width = width;
        color_desc.height = height;
        color_desc.format = tgfx::PixelFormat::RGBA8_UNorm;
        color_desc.usage =
            tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopySrc | tgfx::TextureUsage::CopyDst;
        auto depth_desc = color_desc;
        depth_desc.format = tgfx::PixelFormat::D32F;
        depth_desc.usage = tgfx::TextureUsage::DepthStencilAttachment | tgfx::TextureUsage::CopySrc;
        termin::RenderTargetContext target;
        target.name = "main";
        target.render_rect = {0, 0, width, height};
        target.view.primary.emplace().position = {0, 0, 3};
        target.output_color.texture = device.create_texture(color_desc);
        target.output_depth_tex = device.create_texture(depth_desc);
        target.output_depth_format = depth_desc.format;
        require(target.output_color.texture && target.output_depth_tex, "could not allocate fixture target");
        const std::unordered_map<std::string, termin::RenderTargetContext> targets{{target.name, target}};

        device.clear_texture(target.output_color.texture, {0, 0, 0, 1}, termin::Bounds2i::from_size(width, height));
        require(
            termin::render_scene_pipeline_offscreen(renderer, *forward, scene_handle, targets, {}, lights, target.name),
            "Default execution failed");
        device.wait_idle();
        check_output("Default", device, target.output_color.texture);

        device.clear_texture(target.output_color.texture, {0, 0, 0, 1}, termin::Bounds2i::from_size(width, height));
        require(termin::render_scene_pipeline_offscreen(
                    renderer, *deferred, scene_handle, targets, {}, lights, target.name),
                "DeferredPrototype execution failed with no shadow maps");
        device.wait_idle();
        check_output("DeferredPrototype without shadow maps", device, target.output_color.texture);

        lights[0].shadows.enabled = true;
        lights[0].shadows.map_resolution = 256;
        device.clear_texture(target.output_color.texture, {0, 0, 0, 1}, termin::Bounds2i::from_size(width, height));
        termin::FrameGraphCapture base_ao, normal_rough, metal_emit;
        termin::FrameGraphCaptureRequest base_request{.resource = gbuffer->base_ao_res, .capture = &base_ao};
        termin::FrameGraphCaptureRequest normal_request{.resource = gbuffer->normal_rough_res,
                                                        .capture = &normal_rough};
        termin::FrameGraphCaptureRequest metal_request{.resource = gbuffer->metal_emit_res, .capture = &metal_emit};
        require(termin::render_scene_pipeline_offscreen(renderer,
                                                        *deferred,
                                                        scene_handle,
                                                        targets,
                                                        {},
                                                        lights,
                                                        target.name,
                                                        {&base_request, &normal_request, &metal_request}),
                "DeferredPrototype execution failed");
        device.wait_idle();
        check_output("DeferredPrototype with shadow maps", device, target.output_color.texture);
        const auto& opaque_draws = forward_opaque->entity_names;
        require(
            opaque_draws.size() == 2 &&
                std::ranges::all_of(opaque_draws, [](const auto& name) { return name.starts_with("Final color "); }),
            "only final-color meshes may be submitted by the filtered forward pass");
        std::vector<float> gbuffer_pixels;
        require(base_ao.read_color_rgba_float(gbuffer_pixels) && normal_rough.has_capture() && metal_emit.has_capture(),
                "all G-buffer planes must be capturable");
        const size_t base_sample = (width * (height / 2) + width / 4) * 4;
        require(gbuffer_pixels.size() > base_sample && gbuffer_pixels[base_sample] > 0.7f,
                "the standard surface must populate the G-buffer");

        // Two isolated pools of light. Forty weak emitters and the two
        // equivalent strong ones must agree, including bits in the high word.
        const auto glass = make_material("cluster-transparent", make_pbr_shader(), true);
        add_quad(scene, "Lit transparent", mesh, glass, 0.5, 0.0, 0.05, 0.25);
        auto sample_rooms = [&](termin::RenderPipeline& pipeline, int copies) {
            std::vector<termin::Light> lamps;
            for (int room = 0; room < 2; ++room) {
                for (int i = 0; i < copies; ++i) {
                    auto& l = lamps.emplace_back();
                    l.type = termin::LightType::Point;
                    l.stable_id = 100 * room + i + 1;
                    l.position = {room ? 0.5 : -0.5, 0, 0.5};
                    l.range = 0.65;
                    l.color = room ? termin::Vec3{0, 1, 0} : termin::Vec3{1, 0, 0};
                    l.intensity = (room ? 6.0 : 1.5) / copies;
                }
            }
            if (copies > 1) {
                std::reverse(lamps.begin(), lamps.end());
                auto distant = lamps.front();
                distant.position.x = 100;
                distant.stable_id = 999;
                lamps.insert(lamps.begin(), distant);
            }
            device.clear_texture(target.output_color.texture, {0, 0, 0, 1}, termin::Bounds2i::from_size(width, height));
            require(termin::render_scene_pipeline_offscreen(renderer, pipeline, scene_handle, targets, {}, lamps,
                                                             target.name), "room lighting failed");
            device.wait_idle();
            return std::array{read_pixel(device, target.output_color.texture, width / 4, height / 2)[0],
                              read_pixel(device, target.output_color.texture, 3 * width / 4, height / 2)[1]};
        };
        std::array<float, 2> reference{};
        for (auto* pipeline : {forward.get(), deferred.get()}) {
            const auto few = sample_rooms(*pipeline, 1);
            const auto many = sample_rooms(*pipeline, 20);
            std::printf("Room lighting (opaque, transparent) %.3f %.3f vs %.3f %.3f\n",
                        few[0], few[1], many[0], many[1]);
            for (int i = 0; i < 2; ++i) {
                require(few[i] > 0.08 && few[i] < 0.97, "reference must be lit and unsaturated");
                require(std::abs(few[i] - many[i]) < 0.02, "cluster sum differs from full direct sum");
                if (pipeline == forward.get()) reference[i] = few[i];
                else require(std::abs(reference[i] - many[i]) < 0.03, "Forward and Deferred room lighting differ");
            }
        }
        deferred.reset();
        forward.reset();
        device.destroy(target.output_depth_tex);
        device.destroy(target.output_color.texture);
    }

} // namespace

int main(int argc, char** argv) {
    if (!tgfx::backend_is_compiled(tgfx::BackendType::Vulkan)) {
        std::printf("Vulkan backend not compiled\n");
        return 0;
    }
    if (argc > 0) {
        const auto compiler = std::filesystem::absolute(argv[0]).parent_path() /
#ifdef _WIN32
                              "termin_shaderc.exe";
#else
                              "termin_shaderc";
#endif
        if (std::filesystem::is_regular_file(compiler))
            termin::tgfx2_set_shader_compiler_path(compiler.string().c_str());
    }
    termin::tgfx2_set_shader_dev_compile_enabled(true);
    termin::bootstrap::bootstrap_runtime();
    int result = 0;
    try {
        std::unique_ptr<tgfx::GraphicsHost> host;
        try {
            host = tgfx::GraphicsHost::create_isolated(tgfx::BackendType::Vulkan);
        } catch (const std::exception& error) {
            throw std::runtime_error(std::string("Failed to create Vulkan device: ") + error.what());
        }
        run(*host);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        result = 1;
    }
    termin::bootstrap::shutdown_runtime();
    return result;
}

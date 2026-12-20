#include <termin/render/execute_context.hpp>
#include <termin/render/color_pass.hpp>
#include <tc_profiler.h>
#include <algorithm>
#include <cstdlib>
#include <termin/render/standard_deferred_lighting_pass.hpp>
#include <termin/render/standard_gbuffer_pass.hpp>

#include <components/mesh_component.hpp>
#include <termin/render/mesh_renderer.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/scene_render_services.hpp>
#include <termin/tc_scene.hpp>

#include <tgfx/resources/tc_material_registry.h>
#include <tgfx/resources/tc_mesh_registry.h>
#include <tgfx/resources/tc_shader_registry.h>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>
#include <tgfx/tgfx_shader_handle.hpp>
#include <tgfx2/device_factory.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

extern "C" {
#include <core/tc_entity_pool.h>
#include <core/tc_scene_pool.h>
#include <core/tc_scene_render_state.h>
#include <termin_scene/internal/tc_scene_extension_registry.h>
}

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

    const bool benchmark = std::getenv("TERMIN_BENCH_CONTACT_SHADOWS") != nullptr;
    const uint32_t WIDTH = benchmark ? 1280 : 64;
    const uint32_t HEIGHT = benchmark ? 720 : 64;

    constexpr const char* STANDARD_EVALUATOR = R"slang(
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
    surface.base_color = float3(0.2, 0.4, 0.6);
    surface.normal_world = normalize(input.normal_world);
    surface.metallic = 0.25;
    surface.perceptual_roughness = 0.35;
    surface.occlusion = 0.75;
    surface.emission = float3(0.02, 0.04, 0.06);
    surface.opacity = 1.0;
    return surface;
}
)slang";

    struct SmokeVertex {
        float position[3];
        float normal[3];
        float uv[2];
        float tangent[4];
    };

    struct ScopedArtifactConfiguration {
        std::filesystem::path root;

        ScopedArtifactConfiguration() {
            const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
            root = std::filesystem::temp_directory_path() /
                   ("termin-standard-gbuffer-pixel-smoke-" + std::to_string(unique));
            std::filesystem::remove_all(root);
            termin::tgfx2_set_shader_artifact_root(root.string().c_str());
            termin::tgfx2_set_shader_cache_root("");
#ifdef TERMIN_STANDARD_GBUFFER_PIXEL_SMOKE_SHADERC
            termin::tgfx2_set_shader_compiler_path(TERMIN_STANDARD_GBUFFER_PIXEL_SMOKE_SHADERC);
#endif
            termin::tgfx2_set_shader_dev_compile_enabled(true);
        }

        ~ScopedArtifactConfiguration() {
            termin::tgfx2_set_shader_dev_compile_enabled(false);
            termin::tgfx2_set_shader_compiler_path("");
            termin::tgfx2_set_shader_cache_root("");
            termin::tgfx2_set_shader_artifact_root("");
            std::filesystem::remove_all(root);
        }
    };

    bool near(float actual, float expected, float tolerance = 0.04f) {
        return std::abs(actual - expected) <= tolerance;
    }

    termin::TcShader create_surface_producer() {
        const char* semantics[] = {
            "world_pos",
            "normal_world",
            "uv",
            "tangent_world",
            "bitangent_world",
            "tbn_valid",
        };
        const uint32_t types[] = {
            TC_SHADER_CONTRACT_VALUE_FLOAT3,
            TC_SHADER_CONTRACT_VALUE_FLOAT3,
            TC_SHADER_CONTRACT_VALUE_FLOAT2,
            TC_SHADER_CONTRACT_VALUE_FLOAT3,
            TC_SHADER_CONTRACT_VALUE_FLOAT3,
            TC_SHADER_CONTRACT_VALUE_FLOAT,
        };
        tc_shader_fragment_input inputs[6]{};
        for (uint32_t index = 0; index < 6u; ++index) {
            std::snprintf(inputs[index].semantic, sizeof(inputs[index].semantic), "%s", semantics[index]);
            inputs[index].type = types[index];
        }

        const tc_shader_surface_producer_desc producer = {
            TC_SHADER_SURFACE_PRODUCER_SCHEMA_VERSION,
            TC_STANDARD_PBR_SURFACE_CONTRACT_ID,
            TC_STANDARD_PBR_SURFACE_CONTRACT_VERSION,
            "TerminStandardSurfaceV1",
            "evaluate_standard_surface",
            STANDARD_EVALUATOR,
            "termin.surface.standard-pbr@1:gbuffer-pixel-smoke:v1",
            inputs,
            6u,
            nullptr,
            0u,
        };

        termin::TcShaderCreateInfo create_info{};
        create_info.sources.fragment = STANDARD_EVALUATOR;
        create_info.sources.name = "StandardGBufferPixelSmokeProducer";
        create_info.sources.fragment_entry = "evaluate_standard_surface";
        create_info.uuid = "termin-standard-gbuffer-pixel-smoke-producer";
        create_info.language = TC_SHADER_LANGUAGE_SLANG;
        create_info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
        create_info.surface_producer = &producer;
        return termin::TcShader::from_sources(create_info);
    }

    termin::TcMaterial create_material(const termin::TcShader& producer) {
        termin::TcMaterial material = termin::TcMaterial::create("StandardGBufferPixelSmokeMaterial",
                                                                 "termin-standard-gbuffer-pixel-smoke-material");
        if (!material.is_valid()) {
            return {};
        }
        auto draft = material.edit();
        tc_material_phase* phase = draft.add_phase(producer.handle, "opaque", 0);
        if (!phase) {
            return {};
        }
        phase->state = tc_render_state_opaque();
        phase->state.cull = 0;
        if (!draft.commit())
            return {};
        return material;
    }

    termin::TcMesh create_mesh() {
        const SmokeVertex vertices[] = {
            {{-0.7f, -0.7f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
            {{0.7f, -0.7f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
            {{0.0f, 0.7f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.5f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
        };
        const uint32_t indices[] = {0, 1, 2};
        const tc_vertex_layout layout = tc_vertex_layout_pos_normal_uv_tangent();
        termin::TcMeshCreateInfo create_info;
        create_info.data = termin::TcMeshInterleavedDataView{vertices, 3, indices, 3, &layout};
        create_info.name = "StandardGBufferPixelSmokeTriangle";
        create_info.uuid_hint = "termin-standard-gbuffer-pixel-smoke-triangle";
        return termin::TcMesh::from_interleaved(create_info);
    }

    termin::TcSceneRef create_scene(const termin::TcMesh& mesh, const termin::TcMaterial& material,
                                    tc_entity_handle& receiver) {
        termin::TcSceneRef scene = termin::TcSceneRef::create("standard-gbuffer-pixel-smoke");
        termin::Entity entity = scene.create_entity("StandardGBufferTriangle");
        if (!entity.valid()) {
            return {};
        }
        auto* mesh_component = new termin::MeshComponent();
        mesh_component->set_mesh(mesh);
        entity.add_component(mesh_component);
        auto* renderer = new termin::MeshRenderer();
        renderer->set_material(material);
        renderer->bake_static = true;
        entity.add_component(renderer);
        receiver = entity.handle();
        return scene;
    }

    tgfx::TextureHandle create_color_target(tgfx::IRenderDevice& device, uint32_t samples = 1) {
        tgfx::TextureDesc desc;
        desc.width = WIDTH;
        desc.height = HEIGHT;
        desc.sample_count = samples;
        desc.format = tgfx::PixelFormat::RGBA16F;
        desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopySrc |
                     tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopyDst;
        return device.create_texture(desc);
    }

    // Both RGB and the normal encode barycentric weights. At partially
    // covered pixels an extrapolation outside any edge makes a channel
    // negative, even after resolving against the black clear colour.
    bool check_msaa_edges(termin::StandardGBufferPass& pass, termin::ExecuteContext& context,
                          termin::TcSceneRenderItemSource& source, termin::RenderItemSnapshot& snapshot,
                          tc_entity_handle receiver) {
        struct Vertex {
            SmokeVertex geometry;
            float color[4];
        };
        const Vertex vertices[] = {
            {{{-0.7f, -0.7f, 0}, {1, 0, 0}, {0, 0}, {0, 1, 0, 1}}, {1, 0, 0, 1}},
            {{{0.7f, -0.7f, 0}, {0, 1, 0}, {1, 0}, {1, 0, 0, 1}}, {0, 1, 0, 1}},
            {{{0, 0.7f, 0}, {0, 0, 1}, {0.5f, 1}, {1, 0, 0, 1}}, {0, 0, 1, 1}},
        };
        const uint32_t indices[] = {0, 1, 2};
        auto layout = tc_vertex_layout_pos_normal_uv_tangent();
        if (!tc_vertex_layout_add(&layout, "color", 4, TC_ATTRIB_FLOAT32, 5))
            return false;
        termin::TcMeshCreateInfo info;
        info.data = termin::TcMeshInterleavedDataView{vertices, 3, indices, 3, &layout};
        info.name = "StandardGBufferMSAAEdges";
        const auto mesh = termin::TcMesh::from_interleaved(info);
        if (!mesh.is_valid())
            return false;
        auto* component = termin::Entity(receiver).get_component<termin::MeshComponent>();
        if (!component)
            return false;
        component->set_mesh(mesh);
        if (!source.publish(snapshot, {}))
            return false;

        auto& render = *context.ctx2;
        auto& device = render.device();
        auto msaa = context;
        msaa.tex2_writes.clear();
        for (const auto& name : {pass.base_ao_res, pass.normal_rough_res, pass.metal_emit_res})
            msaa.tex2_writes.emplace(name, create_color_target(device, 4));
        auto depth = device.texture_desc(context.tex2_depth_writes.at(pass.depth_res));
        depth.sample_count = 4;
        msaa.tex2_depth_writes[pass.depth_res] = device.create_texture(depth);
        const auto depth_target = msaa.tex2_depth_writes.at(pass.depth_res);
        const bool allocated = depth_target && std::all_of(msaa.tex2_writes.begin(), msaa.tex2_writes.end(),
                                                          [](const auto& target) { return bool(target.second); });
        if (allocated) {
            render.begin_frame();
            pass.execute(msaa);
            for (const auto& name : {pass.base_ao_res, pass.normal_rough_res})
                render.blit(msaa.tex2_writes.at(name), context.tex2_writes.at(name));
            render.end_frame();
            device.wait_idle();
        }
        for (const auto& [name, handle] : msaa.tex2_writes)
            if (handle)
                device.destroy(handle);
        if (depth_target)
            device.destroy(depth_target);
        if (!allocated) {
            std::fprintf(stderr, "Failed to create MSAA G-buffer textures\n");
            return false;
        }

        std::vector<float> pixels(WIDTH * HEIGHT * 4u);
        for (const auto& name : {pass.base_ao_res, pass.normal_rough_res}) {
            if (!device.read_texture_rgba_float(context.tex2_writes.at(name), pixels.data()))
                return false;
            size_t partial = 0;
            const float alpha = name == pass.base_ao_res ? 0.75f : 0.35f;
            for (size_t i = 0; i < pixels.size(); i += 4) {
                if (pixels[i + 3] <= 0 || pixels[i + 3] > 0.9f * alpha)
                    continue;
                ++partial;
                for (size_t c = 0; c < 3; ++c) {
                    if (!(pixels[i + c] >= -0.0001f)) {
                        std::fprintf(stderr, "Extrapolated %s at pixel %zu: %g\n", name.c_str(), i / 4, pixels[i + c]);
                        return false;
                    }
                }
            }
            if (!partial)
                return false;
        }
        return true;
    }

    int run_smoke() {
        ScopedArtifactConfiguration artifacts;
        termin::TcShader producer = create_surface_producer();
        termin::TcMaterial material = create_material(producer);
        termin::TcMesh mesh = create_mesh();
        tc_entity_handle receiver = TC_ENTITY_HANDLE_INVALID;
        termin::TcSceneRef scene = create_scene(mesh, material, receiver);
        if (!producer.is_valid() || !material.is_valid() || !mesh.is_valid() || !scene.valid()) {
            std::fprintf(stderr, "Failed to create StandardGBufferPass smoke scene resources\n");
            return 1;
        }

        std::unique_ptr<tgfx::IRenderDevice> device;
        try {
            device = tgfx::create_device(tgfx::BackendType::Vulkan);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "Failed to create Vulkan device: %s\n", error.what());
            return 1;
        }

        const tgfx::TextureHandle base_ao = create_color_target(*device);
        const tgfx::TextureHandle normal_rough = create_color_target(*device);
        const tgfx::TextureHandle metal_emit = create_color_target(*device);
        tgfx::TextureDesc depth_desc;
        depth_desc.width = WIDTH;
        depth_desc.height = HEIGHT;
        depth_desc.format = tgfx::PixelFormat::D32F;
        depth_desc.usage = tgfx::TextureUsage::DepthStencilAttachment | tgfx::TextureUsage::CopySrc |
                           tgfx::TextureUsage::Sampled;
        const tgfx::TextureHandle depth = device->create_texture(depth_desc);
        if (!base_ao || !normal_rough || !metal_emit || !depth) {
            std::fprintf(stderr, "Failed to create StandardGBufferPass MRT textures\n");
            return 1;
        }

        tgfx::PipelineCache cache(*device);
        tgfx::RenderContext2 render_context(*device, cache);
        termin::RenderItemSnapshot snapshot;
        termin::TcSceneRenderItemSource source(scene.handle());
        termin::RenderItemSourceRequest source_request{};
        source_request.debug_name = "StandardGBufferPixelSmoke";
        if (!source.publish(snapshot, source_request)) {
            std::fprintf(stderr, "Failed to publish StandardGBufferPass RenderItem snapshot\n");
            return 1;
        }

        termin::ExecuteContext context;
        context.ctx2 = &render_context;
        context.render_item_snapshot = &snapshot;
        context.tex2_writes.emplace("gbuffer_base_ao", base_ao);
        context.tex2_writes.emplace("gbuffer_normal_rough", normal_rough);
        context.tex2_writes.emplace("gbuffer_metal_emit", metal_emit);
        context.tex2_depth_writes.emplace("scene_depth", depth);
        context.render_rect = {0, 0, static_cast<int>(WIDTH), static_cast<int>(HEIGHT)};
        context.view.primary = termin::RenderCamera{};
        termin::SceneRenderServices scene_services(scene);
        termin::RenderExecutionCapabilities capabilities;
        capabilities.add(scene_services);
        context.capabilities = &capabilities;

        termin::StandardGBufferPass pass;
        std::vector<termin::TcShader> packaged_usages;
        pass.collect_scene_shader_usages(
            scene.handle(), [&](termin::TcShader shader) { packaged_usages.push_back(std::move(shader)); });
        render_context.begin_frame();
        pass.execute(context);
        render_context.end_frame();
        device->wait_idle();

        std::vector<float> base_pixels(WIDTH * HEIGHT * 4u);
        std::vector<float> normal_pixels(WIDTH * HEIGHT * 4u);
        std::vector<float> metal_pixels(WIDTH * HEIGHT * 4u);
        std::vector<float> depth_pixels(WIDTH * HEIGHT);
        const bool read_ok = device->read_texture_rgba_float(base_ao, base_pixels.data()) &&
                             device->read_texture_rgba_float(normal_rough, normal_pixels.data()) &&
                             device->read_texture_rgba_float(metal_emit, metal_pixels.data()) &&
                             device->read_texture_depth_float(depth, depth_pixels.data());
        const size_t center = (HEIGHT / 2u * WIDTH + WIDTH / 2u);
        const size_t corner = 0;
        const float* base = &base_pixels[center * 4u];
        const float* normal = &normal_pixels[center * 4u];
        const float* metal = &metal_pixels[center * 4u];

        const bool center_ok = near(base[0], 0.2f) && near(base[1], 0.4f) && near(base[2], 0.6f) &&
                               near(base[3], 0.75f) && near(normal[0], 0.0f) && near(normal[1], 0.0f) &&
                               near(normal[2], 1.0f) && near(normal[3], 0.35f) && near(metal[0], 0.25f) &&
                               near(metal[1], 0.02f) && near(metal[2], 0.04f) && near(metal[3], 0.06f) &&
                               depth_pixels[center] < 0.99f;
        const bool corner_ok = near(base_pixels[corner * 4u], 0.0f) && near(normal_pixels[corner * 4u], 0.0f) &&
                               near(metal_pixels[corner * 4u], 0.0f) && depth_pixels[corner] > 0.99f;

        std::printf("base/AO center: %.3f %.3f %.3f %.3f\n", base[0], base[1], base[2], base[3]);
        std::printf("normal/rough center: %.3f %.3f %.3f %.3f\n", normal[0], normal[1], normal[2], normal[3]);
        std::printf("metal/emission center: %.3f %.3f %.3f %.3f\n", metal[0], metal[1], metal[2], metal[3]);
        std::printf("depth center/corner: %.3f %.3f\n", depth_pixels[center], depth_pixels[corner]);

        // Select the bottom-left texel independently of the material's UV0.
        // Its diagnostic sky visibility is zero, but its diffuse irradiance
        // includes all baked sources. A bright sky and SH field must not add
        // a second diffuse term in the subsequent deferred lighting pass.
        std::array<uint8_t, 8> sky{};
        sky.fill(255);
        std::array<float, 8 * 12> sh{};
        for (size_t i = 0; i < sky.size(); ++i)
            sh[12 * i] = 8.0f;
        constexpr std::array<float, 16> atlas{1, 0, 0, 0,  1, 0, 0, 0,  0, 2, 0.5f, 4,  1, 0, 0, 0};
        constexpr std::array<float, 6> lightmap_uv{0.25f, 0.75f, 0.25f, 0.75f, 0.25f, 0.75f};
        const tc_sky_visibility field{sky.data(), 2, 2, 2, {-1, -1, -1}, 2, 0, nullptr, sh.data(), atlas.data(), 2, 2};
        const tc_lightmap_binding binding{tc_entity_uuid(receiver), lightmap_uv.data(), 3};
        if (!tc_scene_set_sky_visibility_with_lightmaps(scene.handle(), &field, &binding, 1) ||
            !source.publish(snapshot, source_request)) {
            std::fprintf(stderr, "Failed to publish lightmapped triangle\n");
            return 1;
        }
        tc_scene_set_ambient_srgb_color(scene.handle(), {1, 1, 1, 1}, 2.0f);
        std::vector<termin::TcShader> lightmap_usages;
        pass.collect_scene_shader_usages(
            scene.handle(), [&](termin::TcShader shader) { lightmap_usages.push_back(std::move(shader)); });
        // The compiled draw still has lightmap UVs and owns the matching
        // atlas even when the editor detaches the bake before execution.
        if (!tc_scene_set_sky_visibility(scene.handle(), nullptr)) {
            std::fprintf(stderr, "Failed to detach the captured G-buffer lightmap\n");
            return 1;
        }
        const auto hdr = create_color_target(*device);
        termin::StandardDeferredLightingPass resolve;
        resolve.shadow_res.clear();
        context.tex2_reads.emplace(resolve.base_ao_res, base_ao);
        context.tex2_reads.emplace(resolve.normal_rough_res, normal_rough);
        context.tex2_reads.emplace(resolve.metal_emit_res, metal_emit);
        context.tex2_reads.emplace(resolve.background_res, normal_rough);
        context.tex2_depth_reads.emplace(resolve.depth_res, depth);
        context.tex2_writes.emplace(resolve.output_res, hdr);
        render_context.begin_frame();
        pass.execute(context);
        resolve.execute(context);
        render_context.end_frame();
        device->wait_idle();
        std::vector<float> hdr_pixels(WIDTH * HEIGHT * 4u);
        const bool lightmap_read = device->read_texture_rgba_float(base_ao, base_pixels.data()) &&
                                   device->read_texture_rgba_float(normal_rough, normal_pixels.data()) &&
                                   device->read_texture_rgba_float(metal_emit, metal_pixels.data()) &&
                                   device->read_texture_rgba_float(hdr, hdr_pixels.data());
        const float* lit = &hdr_pixels[center * 4u];
        constexpr float weight = 0.75f * (1.0f - 0.25f); // AO and dielectric fraction
        constexpr std::array expected{0.02f + 0.2f * 2.0f * weight, 0.04f + 0.4f * 0.5f * weight,
                                      0.06f + 0.6f * 4.0f * weight};
        std::printf("lightmapped G-buffer AO %.3f, metallic %.3f, lighting %.3f %.3f %.3f\n",
                    base[3], metal[0], lit[0], lit[1], lit[2]);
        bool lightmap_ok = lightmap_read && near(base[3], 0.75f, 0.001f) && near(normal[3], -0.35f, 0.001f) &&
                           near(metal[0], 0.25f, 0.001f) &&
                           lightmap_usages.size() == 1 &&
                           lightmap_usages.front().fragment_source().find("#define TERMIN_LIGHTMAPPED 1") != std::string::npos;
        for (size_t c = 0; c < 3; ++c)
            lightmap_ok &= near(metal[c + 1], expected[c], 0.005f) && near(lit[c], expected[c], 0.005f);
        // The true emissive term and lightmapped diffuse share metal_emit.
        // Only the latter should be attenuated, exactly once.
        termin::ViewLighting plan;
        scene_services.view_lighting = &plan;
        for (const double lift : {0.0, 0.075, 0.18, 0.0}) {
            termin::ContactShadowCollector contacts(context.view);
            const double x = 1.0 / WIDTH;
            contacts.add({x, -0.1, lift}, {x, 0.1, lift}, 0.18);
            contacts.finish(plan.contacts);
            render_context.begin_frame();
            pass.execute(context);
            resolve.execute(context);
            render_context.end_frame();
            device->wait_idle();
            lightmap_ok &= device->read_texture_rgba_float(hdr, hdr_pixels.data());
            const float visibility = lift == 0 ? 0.38f : lift < 0.15 ? 0.69f : 1.f;
            for (size_t c = 0; c < 3; ++c) {
                const float emission = 0.02f * float(c + 1);
                lightmap_ok &= near(lit[c], emission + (expected[c] - emission) * visibility, 0.005f);
            }
            std::printf("G-buffer contact lift %.3f, lighting %.3f %.3f %.3f\n", lift, lit[0], lit[1], lit[2]);
        }
        if (benchmark) {
            termin::ColorPassConfig config;
            config.environment_res.clear();
            config.shadow_res.clear();
            config.output_res = resolve.output_res;
            termin::ColorPass forward(config);
            tc_profiler_set_enabled(true);
            for (const bool deferred : {false, true}) {
                for (int feet : {0, 2, 16}) {
                    termin::ContactShadowCollector contacts(context.view);
                    for (int i = 0; i < feet; ++i) {
                        const double x = (i % 4) * 0.2 - 0.3;
                        const double y = (i / 4) * 0.2 - 0.4;
                        contacts.add({x, y, 0}, {x, y + 0.12, 0}, 0.15);
                    }
                    contacts.finish(plan.contacts);
                    for (int frame = 0; frame < 144; ++frame) {
                        tc_profiler_begin_frame();
                        render_context.begin_frame();
                        if (deferred) {
                            pass.execute(context);
                            resolve.execute(context);
                        } else {
                            forward.execute(context);
                        }
                        render_context.end_frame();
                        tc_profiler_end_frame();
                    }
                    device->wait_idle();
                    std::vector<double> times;
                    for (int i = 0; i < tc_profiler_history_count(); ++i) {
                        const auto* frame = tc_profiler_history_at(i);
                        if (frame && frame->has_gpu_duration) times.push_back(frame->gpu_duration_ms);
                    }
                    if (times.size() < 16 || (!deferred && forward.entity_names.empty())) {
                        std::fprintf(stderr, "Missing contact benchmark draws or GPU timestamps\n");
                        return 1;
                    }
                    std::sort(times.begin(), times.end());
                    std::printf("Contact %s %ux%u, %d segments, %zu samples, median GPU %.5f ms\n",
                                deferred ? "Deferred" : "Forward", WIDTH, HEIGHT, feet, times.size(),
                                times[times.size() / 2]);
                }
            }
            tc_profiler_set_enabled(false);
            forward.destroy();
        }
        scene_services.view_lighting = nullptr;
        if (!lightmap_ok)
            std::fprintf(stderr, "Lightmap was not applied exactly once in the G-buffer and deferred resolve\n");

        const bool edges_ok = check_msaa_edges(pass, context, source, snapshot, receiver);
        if (!edges_ok)
            std::fprintf(stderr, "Standard G-buffer MSAA edge interpolation failed\n");
        resolve.destroy();
        pass.destroy();
        device->destroy(hdr);
        device->destroy(base_ao);
        device->destroy(normal_rough);
        device->destroy(metal_emit);
        device->destroy(depth);
        const bool usage_ok =
            packaged_usages.size() == 1u && packaged_usages[0].is_executable() &&
            packaged_usages[0].fragment_source().find("termin_standard_gbuffer_fs") != std::string::npos;
        if (!read_ok || !center_ok || !corner_ok || cache.size() == 0u || !usage_ok || !lightmap_ok || !edges_ok) {
            std::fprintf(stderr,
                         "StandardGBufferPass pixel smoke failed: read=%s center=%s corner=%s cache=%zu usage=%s\n",
                         read_ok ? "true" : "false",
                         center_ok ? "true" : "false",
                         corner_ok ? "true" : "false",
                         cache.size(),
                         usage_ok ? "true" : "false");
            return 1;
        }
        return 0;
    }

} // namespace

int main() {
    std::printf("--- StandardGBufferPass Vulkan pixel smoke ---\n");
    if (!tgfx::backend_is_compiled(tgfx::BackendType::Vulkan)) {
        std::printf("Vulkan backend not compiled, skipping test\n");
        return 0;
    }

    tc_mesh_init();
    tc_shader_init();
    tc_material_init();
    tc_scene_ext_registry_init();
    tc_scene_render_state_extension_init();
    tc_scene_pool_init();
    tc_surface_contract_registry_clear();
    if (!tc_surface_contract_registry_register_builtins()) {
        std::fprintf(stderr, "Failed to register standard surface contract\n");
        return 1;
    }

    const int result = run_smoke();

    tc_surface_contract_registry_clear();
    tc_scene_pool_shutdown();
    tc_baked_lighting_shutdown();
    tc_scene_ext_registry_shutdown();
    tc_material_shutdown();
    tc_shader_shutdown();
    tc_mesh_shutdown();
    return result;
}

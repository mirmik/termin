#include <termin/lighting/environment_lighting.hpp>
#include <termin/render/builtin_passes.hpp>
#include <termin/lighting/shadow.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/scene_render_services.hpp>
#include <termin/render/skybox_pass.hpp>
#include <termin/render/view_lighting.hpp>
#include <termin/render/standard_deferred_lighting_pass.hpp>
#include <termin/tc_scene.hpp>

#include "thin_wall_probes.hpp"

#include <tgfx/resources/tc_shader_registry.h>
#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/device_factory.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

extern "C" {
#include <core/tc_scene_pool.h>
#include <core/tc_scene_render_state.h>
#include <core/tc_scene_skybox.h>
#include <termin_scene/internal/tc_scene_extension_registry.h>
}

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef TERMIN_DEFERRED_SMOKE_SDL
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#endif

namespace {

    constexpr uint32_t WIDTH = 32;
    constexpr uint32_t HEIGHT = 24;
    constexpr uint32_t SHADOW_SIZE = 64;
    constexpr std::array COLOR_INPUT_NAMES{
        "gbuffer_base_ao", "gbuffer_normal_rough", "gbuffer_metal_emit", "background_color"};

    constexpr termin::LinearColor BASE_AO{0.6f, 0.5f, 0.3f, 0.5f};
    constexpr termin::LinearColor NORMAL_ROUGH{0.0f, 0.0f, 1.0f, 0.5f};
    constexpr termin::LinearColor BACKGROUND{0.125f, 0.25f, 0.375f, 0.75f};
    constexpr std::array EMISSION{0.125f, 0.0625f, 1.25f};

    void require(bool condition, const char* message) {
        if (!condition) {
            throw std::runtime_error(message);
        }
    }

    const char* backend_label(tgfx::BackendType backend) {
        return backend == tgfx::BackendType::Vulkan ? "Vulkan" : tgfx::backend_name(backend);
    }

#ifdef TERMIN_DEFERRED_SMOKE_SDL
    struct SdlGlContext {
        SDL_Window* window = nullptr;
        SDL_GLContext context = nullptr;

        void open() {
            SDL_SetMainReady();
            if (SDL_Init(SDL_INIT_VIDEO) != 0) {
                fail("SDL_Init");
            }
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            window = SDL_CreateWindow("Deferred lighting pixel smoke",
                                      SDL_WINDOWPOS_UNDEFINED,
                                      SDL_WINDOWPOS_UNDEFINED,
                                      WIDTH,
                                      HEIGHT,
                                      SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
            if (!window) {
                fail("SDL_CreateWindow");
            }
            context = SDL_GL_CreateContext(window);
            if (!context) {
                fail("SDL_GL_CreateContext");
            }
            if (SDL_GL_MakeCurrent(window, context) != 0) {
                fail("SDL_GL_MakeCurrent");
            }
        }

        ~SdlGlContext() {
            if (context) {
                SDL_GL_DeleteContext(context);
            }
            if (window) {
                SDL_DestroyWindow(window);
            }
            SDL_Quit();
        }

        static void fail(const char* operation) {
            throw std::runtime_error(std::string("Window creation failed: ") + operation + ": " + SDL_GetError());
        }
    };
#endif

    struct ShaderConfiguration {
        std::filesystem::path cache = std::filesystem::temp_directory_path() /
                                      ("termin-deferred-lighting-smoke-" +
                                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

        ShaderConfiguration() {
#ifdef TERMIN_STANDARD_DEFERRED_LIGHTING_PIXEL_SMOKE_SHADERC
            termin::tgfx2_set_shader_compiler_path(TERMIN_STANDARD_DEFERRED_LIGHTING_PIXEL_SMOKE_SHADERC);
#endif
            termin::tgfx2_set_shader_cache_root(cache.string().c_str());
            termin::tgfx2_set_shader_dev_compile_enabled(true);
        }

        ~ShaderConfiguration() {
            termin::tgfx2_set_shader_dev_compile_enabled(false);
            termin::tgfx2_set_shader_compiler_path("");
            termin::tgfx2_set_shader_cache_root("");
            std::error_code error;
            std::filesystem::remove_all(cache, error);
        }
    };

    tgfx::TextureHandle create_texture(tgfx::IRenderDevice& device,
                                       tgfx::PixelFormat format,
                                       tgfx::TextureUsage usage,
                                       uint32_t width = WIDTH,
                                       uint32_t height = HEIGHT,
                                       uint32_t samples = 1) {
        tgfx::TextureDesc desc;
        desc.width = width;
        desc.height = height;
        desc.format = format;
        desc.sample_count = samples;
        desc.usage = usage;
        const auto texture = device.create_texture(desc);
        require(bool(texture), "Failed to create a deferred lighting smoke texture");
        return texture;
    }

    void draw_depth_rect(tgfx::RenderContext2& render,
                         tgfx::TextureHandle depth,
                         tgfx::ShaderHandle fragment,
                         float clear_depth,
                         const termin::Rect2i& rect) {
        tgfx::RenderPassDesc initializer;
        initializer.has_depth = true;
        initializer.depth.texture = depth;
        initializer.depth.clear_depth = clear_depth;
        require(render.begin_pass(initializer), "Failed to begin synthetic depth pass");
        const auto texture = render.device().texture_desc(depth);
        render.set_viewport(0, 0, static_cast<int>(texture.width), static_cast<int>(texture.height));
        render.set_scissor(rect.x, rect.y, rect.width, rect.height);
        render.set_depth_test(true);
        render.set_depth_write(true);
        render.set_depth_func(tgfx::CompareOp::Less);
        render.set_cull(tgfx::CullMode::None);
        render.bind_shader(render.fsq_vertex_shader(), fragment);
        render.draw_fullscreen_quad();
        render.end_pass();
    }

    termin::RenderCamera create_camera() {
        termin::RenderCamera camera;
        camera.position = {0.4, 0.0, 3.0};
        // On the receiver (z = 0.65), clip.w is 1.25, UV maps to world
        // x = (NDC.x + 0.8) / 2, y = NDC.y, and the fullscreen quad writes depth 0.
        camera.projection(0, 0) = 2.5;
        camera.projection(3, 0) = -1.0;
        camera.projection(1, 1) = 1.25;
        camera.projection(2, 2) = 0.5;
        camera.projection(3, 2) = -0.325;
        camera.projection(2, 3) = 1.0;
        camera.projection(3, 3) = 0.6;
        return camera;
    }

    std::array<termin::Light, 2> create_lights() {
        termin::Light directional;
        directional.direction = {0, 0, -1};
        directional.color = {1, 0, 0};
        directional.intensity = 2;
        directional.shadows.enabled = true;

        termin::Light point;
        point.type = termin::LightType::Point;
        point.position = {0.4, 0, 2};
        point.color = {0, 1, 0};
        point.intensity = 1;
        return {directional, point};
    }

    void clear_color_inputs(termin::ExecuteContext& context, float metallic, const termin::LinearColor& normal_rough,
                            float occlusion) {
        const termin::LinearColor metal_emit{metallic, EMISSION[0], EMISSION[1], EMISSION[2]};
        const termin::LinearColor base{BASE_AO.r, BASE_AO.g, BASE_AO.b, occlusion};
        const std::array input_colors{base, normal_rough, metal_emit, BACKGROUND};
        tgfx::RenderPassDesc initializer;
        for (size_t i = 0; i < input_colors.size(); ++i) {
            tgfx::ColorAttachmentDesc attachment;
            attachment.texture = context.tex2_reads.at(COLOR_INPUT_NAMES[i]);
            attachment.clear_color = input_colors[i];
            initializer.colors.push_back(attachment);
        }
        require(context.ctx2->begin_pass(initializer), "Failed to initialize synthetic G-buffer planes");
        context.ctx2->end_pass();
    }

    using Pixel = std::array<float, 4>;

    Pixel pixel_at(const std::vector<float>& pixels, size_t x, size_t y) {
        const size_t index = (y * WIDTH + x) * 4;
        return {pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3]};
    }

    bool near(float actual, float expected) {
        return std::abs(actual - expected) < 0.005f;
    }

    void print_pixel(const char* label, const Pixel& pixel) {
        std::printf("%s: %.3f %.3f %.3f %.3f\n", label, pixel[0], pixel[1], pixel[2], pixel[3]);
    }

    void check_pixels(const std::vector<float>& pixels, float metallic) {
        const Pixel sky = pixel_at(pixels, 13, 2);
        const Pixel shadowed = pixel_at(pixels, 13, 7);
        const Pixel lit_right = pixel_at(pixels, 22, 7);
        const Pixel lit_below = pixel_at(pixels, 13, 16);
        std::printf("metallic %.2f\n", metallic);
        print_pixel("background", sky);
        print_pixel("shadowed", shadowed);
        print_pixel("lit (right)", lit_right);
        print_pixel("lit (below)", lit_below);
        require(near(sky[0], BACKGROUND.r) && near(sky[1], BACKGROUND.g) && near(sky[2], BACKGROUND.b) &&
                    near(sky[3], BACKGROUND.a),
                "A clear depth pixel did not preserve the background RGBA");
        require(near(shadowed[0], EMISSION[0]), "Directional shadow did not remove the red light");
        require(lit_right[0] > EMISSION[0] + 0.1f && lit_below[0] > EMISSION[0] + 0.1f,
                "Pixels outside the reconstructed shadow quadrant did not receive directional light");
        require(shadowed[1] > EMISSION[1] + 0.025f, "Directional shadow removed the unshadowed green point light");
        for (const Pixel& pixel : {shadowed, lit_right, lit_below}) {
            require(near(pixel[2], EMISSION[2]) && near(pixel[3], 1.0f),
                    "Deferred lighting did not produce opaque HDR emission independently of shadows");
        }
    }

    void check_shader_contract(tgfx::IRenderDevice& device) {
        const auto read = termin::TcShaderRead::read(tc_shader_find("termin-engine-standard-deferred-lighting"));
        termin::Tgfx2ShaderView view;
        require(termin::tc_shader_resolve_tgfx2(read.get(), &device, &view), "Failed to resolve deferred lighting");
        const auto* shader = view.resolved_shader.get();
        require(shader != nullptr, "Deferred lighting did not register its built-in shader");
        const auto* lighting = tc_shader_find_resource_binding(shader, "lighting");
        require(lighting && lighting->scope == TC_SHADER_RESOURCE_SCOPE_PASS,
                "Deferred lights must use the pass-owned lighting block");
        const auto* sky = tc_shader_find_resource_binding(shader, "sky_visibility");
        require(sky && sky->scope == TC_SHADER_RESOURCE_SCOPE_PASS && sky->kind == TC_SHADER_RESOURCE_TEXTURE,
                "Deferred sky visibility must use a pass-owned texture");
        for (const char* name : {"ibl_brdf_lut", "ibl_prefiltered_specular"}) {
            const auto* ibl = tc_shader_find_resource_binding(shader, name);
            require(ibl && ibl->scope == TC_SHADER_RESOURCE_SCOPE_PASS && ibl->kind == TC_SHADER_RESOURCE_TEXTURE,
                    "Deferred IBL must use two pass-owned textures");
        }
        const auto* resources = tc_shader_resource_bindings(shader);
        for (uint32_t i = 0; i < tc_shader_resource_binding_count(shader); ++i) {
            require(resources[i].scope != TC_SHADER_RESOURCE_SCOPE_MATERIAL,
                    "Deferred lighting shader reflected a material-scope resource");
        }
    }

    void run_smoke(tgfx::BackendType backend) {
        ShaderConfiguration shaders;
#ifdef TERMIN_DEFERRED_SMOKE_SDL
        SdlGlContext gl;
        if (backend == tgfx::BackendType::OpenGL) {
            gl.open();
        }
#else
        require(backend != tgfx::BackendType::OpenGL, "SDL context support was not built for this test");
#endif
        std::unique_ptr<tgfx::IRenderDevice> device;
        try {
            device = tgfx::create_device(backend);
        } catch (const std::exception& error) {
            throw std::runtime_error(std::string("Failed to create ") + backend_label(backend) +
                                     " device: " + error.what());
        }
        tgfx::PipelineCache cache(*device);
        tgfx::RenderContext2 render_context(*device, cache);

        auto scene = termin::TcSceneRef::create("deferred-lighting-pixels");
        require(scene.valid(), "Failed to create deferred lighting smoke scene");
        tc_scene_set_ambient_srgb_color(scene.handle(), {1, 1, 1, 1}, 0.0f);
        tc_scene_set_shadow_settings(scene.handle(), TC_SHADOW_METHOD_HARD, 0.0f, 0.0f);
        auto lights = create_lights();
        termin::SceneRenderServices scene_services(scene);
        scene_services.lights = lights;
        termin::RenderExecutionCapabilities capabilities;
        capabilities.add(scene_services);

        const auto depth_usage = tgfx::TextureUsage::DepthStencilAttachment | tgfx::TextureUsage::Sampled;
        const auto shadow_depth =
            create_texture(*device, tgfx::PixelFormat::D32F, depth_usage, SHADOW_SIZE, SHADOW_SIZE);
        const auto scene_depth = create_texture(*device, tgfx::PixelFormat::D32F, depth_usage);
        // The unprojected receiver z = 0.65 maps to light depth 0.2. Omitting
        // the perspective divide reconstructs a point outside the light volume.
        auto light_matrix = termin::Mat44f::identity();
        light_matrix(2, 2) = 2.0f;
        light_matrix(3, 2) = -1.1f;
        termin::ShadowMapArrayResource shadows(SHADOW_SIZE);
        shadows.add_entry({shadow_depth, SHADOW_SIZE, SHADOW_SIZE, light_matrix, 0, 0, 0.0f, 1.0f});

        termin::ExecuteContext context;
        context.ctx2 = &render_context;
        context.capabilities = &capabilities;
        context.view.primary = create_camera();
        context.render_rect = {0, 0, WIDTH, HEIGHT};
        const auto color_input_usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::Sampled;
        for (const char* name : COLOR_INPUT_NAMES) {
            context.tex2_reads.emplace(name, create_texture(*device, tgfx::PixelFormat::RGBA16F, color_input_usage));
        }
        context.tex2_depth_reads.emplace("scene_depth", scene_depth);
        context.frame_graph_resources.emplace("shadow_maps", &shadows);
        const auto hdr = create_texture(
            *device, tgfx::PixelFormat::RGBA16F, tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopySrc);
        context.tex2_writes.emplace("color_hdr", hdr);

        const auto depth_shader_handle = tgfx::register_builtin_shader_from_catalog("termin-engine-shadow");
        const auto depth_shader = termin::TcShaderRead::read(depth_shader_handle);
        tgfx::ShaderHandle depth_fragment;
        require(depth_shader && termin::tc_shader_ensure_tgfx2(depth_shader.get(), device.get(), nullptr, &depth_fragment) &&
                    depth_fragment,
                "Failed to resolve the built-in depth-only fragment shader");

        render_context.begin_frame();
        draw_depth_rect(render_context, scene_depth, depth_fragment, 1.0f, {4, 4, WIDTH - 8, HEIGHT - 8});
        // XY in light space matches world XY, so this region covers
        // x < 0.4375, y < 0 at the world positions sampled by the test.
        draw_depth_rect(render_context, shadow_depth, depth_fragment, 0.8f, {0, 0, 46, SHADOW_SIZE / 2});
        render_context.end_frame();

        termin::StandardDeferredLightingPass pass;
        std::vector<float> pixels(WIDTH * HEIGHT * 4);
        termin::EnvironmentLightingPass environment_pass;
        termin::EnvironmentLightingResource environment;
        const auto render_lighting = [&](float metallic, termin::LinearColor normal_rough = NORMAL_ROUGH,
                                         float occlusion = BASE_AO.a) {
            render_context.begin_frame();
            if (!pass.environment_res.empty())
                environment_pass.execute(context);
            clear_color_inputs(context, metallic, normal_rough, occlusion);
            pass.execute(context);
            render_context.end_frame();
            device->wait_idle();
            require(device->read_texture_rgba_float(hdr, pixels.data()), "Failed to read the deferred HDR output");
        };
        // A metallic surface isolates specular light, since its diffuse weight is zero.
        for (float metallic : {0.0f, 1.0f}) {
            render_lighting(metallic);
            check_pixels(pixels, metallic);
        }
        check_shader_contract(*device);

        // At pixel (22,7), the reconstructed floor is z=0.65. Verify
        // both sides of a tread, the lift curve and the return step.
        render_lighting(0);
        const auto unoccluded = pixel_at(pixels, 22, 7);
        termin::ViewLighting contact_plan;
        scene_services.view_lighting = &contact_plan;
        for (const double lift : {0.0, 0.075, 0.18, -0.12, 0.0}) {
            termin::ContactShadowCollector contacts(context.view);
            const double x = 0.4 + (2.0 * 22.5 / WIDTH - 1.0) * 0.5;
            contacts.add({x, -0.45, 0.65 + lift}, {x, -0.3, 0.65 + lift}, 0.18);
            contacts.finish(contact_plan.contacts);
            render_lighting(0);
            const auto pixel = pixel_at(pixels, 22, 7);
            const float visibility = lift == 0 ? 0.38f : lift == 0.075 ? 0.69f : 1.f;
            print_pixel("deferred foot contact", pixel);
            for (int c = 0; c < 3; ++c)
                require(near(pixel[c], EMISSION[c] + visibility * (unoccluded[c] - EMISSION[c])),
                        "Deferred contact did not match the support height or darkened emission");
        }
        // Two adjacent depth planes form an 18 cm step. Place the contact
        // inside the upper tread but within a radius of the lower one.
        render_context.begin_frame();
        draw_depth_rect(render_context, scene_depth, depth_fragment, 0.09f / 1.43f, {0, 0, WIDTH / 2, HEIGHT});
        render_context.end_frame();
        scene_services.view_lighting = nullptr;
        render_lighting(0);
        const auto low = pixel_at(pixels, 15, 12);
        const auto high = pixel_at(pixels, 16, 12);
        termin::ContactShadowCollector step(context.view);
        step.add({0.418, -0.1, 0.83}, {0.418, 0.1, 0.83}, 0.18);
        step.finish(contact_plan.contacts);
        scene_services.view_lighting = &contact_plan;
        render_lighting(0);
        require(pixel_at(pixels, 15, 12) == low && pixel_at(pixels, 16, 12)[0] < high[0] - 0.05f,
                "Contact crossed the edge onto a lower tread or missed its support");
        scene_services.view_lighting = nullptr;
        render_context.begin_frame();
        draw_depth_rect(render_context, scene_depth, depth_fragment, 1.0f, {4, 4, WIDTH - 8, HEIGHT - 8});
        render_context.end_frame();

        // Only -Z sees the blocker. Other faces project the receiver beyond
        // the far plane, so choosing face zero unconditionally fails this test.
        const auto sun_map = shadows[0];
        auto empty_face = light_matrix;
        empty_face(3, 2) = 2.0f;
        for (auto type : {termin::LightType::Point, termin::LightType::Spot}) {
            lights[1].type = type;
            lights[1].shadows.enabled = true;
            lights[1].direction = {0, 0, -1};
            lights[1].inner_angle = 1.0;
            lights[1].outer_angle = 1.2;
            shadows.clear();
            const int faces = type == termin::LightType::Point ? 6 : 1;
            for (int face = 0; face < faces; ++face) {
                shadows.add_entry({shadow_depth, SHADOW_SIZE, SHADOW_SIZE,
                                   face == faces - 1 ? light_matrix : empty_face, 1, face, 0.05f, 10.0f});
            }
            render_lighting(0.0f);
            const auto blocked = pixel_at(pixels, 13, 7);
            require(near(blocked[1], EMISSION[1]) && blocked[0] > EMISSION[0] + 0.1f &&
                        pixel_at(pixels, 22, 7)[1] > EMISSION[1] + 0.025f,
                    "Deferred local shadow did not isolate the owning light and projected region");
            if (backend == tgfx::BackendType::Vulkan) {
                shadows.clear();
                for (int i = 0; i < 16; ++i)
                    shadows.add_entry({shadow_depth, 4, 4, light_matrix, 0, i, 0.05f, 10.f, i * 4, 60, 64, 64});
                for (int face = 0; face < faces; ++face)
                    shadows.add_entry({shadow_depth, 8, 8, face == faces - 1 ? light_matrix : empty_face,
                                       1, face, 0.05f, 10.f, 38, 0, 64, 64});
                for (auto method : {TC_SHADOW_METHOD_PCF, TC_SHADOW_METHOD_POISSON}) {
                    tc_scene_set_shadow_settings(scene.handle(), method, 5.f, 0.f);
                    shadows[15 + faces].atlas_x = 38;
                    render_lighting(0.0f);
                    require(near(pixel_at(pixels, 22, 7)[1], EMISSION[1]), "Deferred filter leaked from lit tile");
                    shadows[15 + faces].atlas_x = 46;
                    render_lighting(0.0f);
                    require(pixel_at(pixels, 13, 7)[1] > EMISSION[1] + 0.025f, "Deferred mixed adjacent atlas tiles");
                }
                tc_scene_set_shadow_settings(scene.handle(), TC_SHADOW_METHOD_HARD, 0.f, 0.f);
            }
            shadows.clear();
            render_lighting(0.0f);
            require(near(pixel_at(pixels, 22, 7)[1], EMISSION[1]), "Missing map leaked direct light");
            lights[1].shadows.enabled = false;
            render_lighting(0.0f);
            require(pixel_at(pixels, 13, 7)[1] > EMISSION[1] + 0.025f, "Explicitly unshadowed lamp disappeared");
        }
        shadows.clear();
        shadows.add_entry(sun_map);
        lights = create_lights();

        // Keep the receiver fixed while translating the camera along view Y.
        // Rows 6..10 cover the final four pixel intervals before the cutoff.
        const auto single_map = shadows[0];
        auto& cascades = lights[0].shadows;
        cascades.cascade_count = 2;
        cascades.blend_distance = 4.0f * 2.0f / HEIGHT;
        for (const float distance : {1.0f, 2.0f}) {
            const float shift = distance + 0.125f;
            auto camera = create_camera();
            camera.position.y = -shift;
            camera.view(3, 1) = shift;
            camera.projection(3, 1) = -shift * camera.projection(1, 1);
            context.view.primary = camera;
            shadows.clear();
            render_lighting(0.0f);
            const auto lit = pixels;
            shadows.add_entry({shadow_depth, SHADOW_SIZE, SHADOW_SIZE, light_matrix, 0, 0, 0.0f, distance - 0.5f});
            shadows.add_entry({shadow_depth, SHADOW_SIZE, SHADOW_SIZE, light_matrix, 0, 1, distance - 0.5f, distance});
            cascades.cascade_blend = true;
            render_lighting(0.0f);
            constexpr std::array expected{0.0f, 0.0f, 0.15625f, 0.5f, 0.84375f, 1.0f, 1.0f};
            for (size_t i = 0; i < expected.size(); ++i) {
                const float direct = pixel_at(lit, 13, i + 5)[0] - EMISSION[0];
                require(direct > 0.1f, "Missing directional light reference for cascade fade");
                const float visibility = (pixel_at(pixels, 13, i + 5)[0] - EMISSION[0]) / direct;
                require(near(visibility, expected[i]), "Unexpected visibility across the last shadow cascade");
            }
            cascades.cascade_blend = false;
            render_lighting(0.0f);
            require(near(pixel_at(pixels, 13, 9)[0], EMISSION[0]) &&
                        near(pixel_at(pixels, 13, 11)[0], pixel_at(lit, 13, 11)[0]),
                    "Disabling cascade blending did not retain the hard cutoff");
        }
        shadows.clear();
        shadows.add_entry(single_map);
        context.view.primary = create_camera();
        lights = create_lights();

        // The first map belongs to the directional light, even when it is
        // second in the light array. Depth 0.2 with a split length of 2
        // needs a total receiver bias of at least 0.4 scene units.
        std::swap(lights[0], lights[1]);
        lights[0].shadows.bias = 1.0;
        shadows[0].light_index = 1;
        shadows[0].cascade_split_far = 2.0f;
        const auto check_bias = [&](float scene_bias, float light_bias, bool shadowed) {
            lights[1].shadows.bias = light_bias;
            tc_scene_set_shadow_settings(scene.handle(), TC_SHADOW_METHOD_HARD, 0.0f, scene_bias);
            render_lighting(0.0f);
            const float red = pixel_at(pixels, 13, 7)[0];
            require(shadowed ? near(red, EMISSION[0]) : red > EMISSION[0] + 0.1f,
                    "Deferred receiver bias did not match the map's light and split range");
        };
        check_bias(0, 0.25f, true);
        check_bias(0.25f, 0, true);
        check_bias(0.25f, 0.25f, false);
        check_bias(0, 0.5f, false);
        check_bias(0.5f, 0, false);
        tc_scene_set_shadow_settings(scene.handle(), TC_SHADOW_METHOD_HARD, 0.0f, 0.0f);
        lights = create_lights();
        shadows[0].light_index = 0;
        shadows[0].cascade_split_far = 1.0f;

        // Only the local light contributes green above emission. Divide by its
        // unattenuated response at the same pixel to cancel the material BRDF.
        const termin::Vec3 receiver{0.4 + 0.5 / WIDTH, 1.0 / HEIGHT, 0.65};
        auto& local = lights[1];
        local.position = {0.4, 0, 2.17};
        local.direction = {0, 0, -1};
        local.intensity = 8;
        const auto green = [&]() {
            scene_services.lights = lights;
            render_lighting(0.0f);
            return pixel_at(pixels, WIDTH / 2, HEIGHT / 2)[1] - EMISSION[1];
        };
        const float reference = green();
        require(reference > 0.2f, "Missing local light reference");
        local.attenuation = {1.25, 0, 1};
        const double distance = (local.position - receiver).norm();
        for (auto type : {termin::LightType::Point, termin::LightType::Spot}) {
            local.type = type;
            for (double fraction : {0.0, 0.75, 0.8, 0.85, 0.9, 0.95, 1.0, 1.001}) {
                local.range = fraction > 0 ? distance / fraction : 0.0;
                const double cpu = local.sample(receiver).attenuation;
                const double gpu = green() / reference;
                require(std::abs(cpu - gpu) < 0.002, "Deferred local light attenuation differs from Light::sample");
            }
        }
        lights = create_lights();
        scene_services.lights = lights;

        // Occluding the whole sky must not attenuate the directional light,
        // the point light, their specular response or the HDR emission.
        const std::array<uint8_t, 18> closed{};
        const tc_sky_visibility enclosed{closed.data(), 3, 3, 2, {-1, -1, 0}, 1.0f, 0, nullptr, nullptr};
        require(tc_scene_set_sky_visibility(scene.handle(), &enclosed), "Failed to attach a closed probe volume");
        // A fullscreen-only view still carries the bake selected during collection.
        termin::TcSceneRenderItemSource source(scene.handle());
        termin::RenderItemSourceRequest request{};
        request.layer_mask = 0;
        termin::RenderItemSnapshot snapshot;
        require(source.publish(snapshot, request), "Failed to capture deferred probes");
        context.render_item_snapshot = &snapshot;
        require(tc_scene_set_sky_visibility(scene.handle(), nullptr), "Failed to clear the probe volume");
        tc_scene_set_ambient_srgb_color(scene.handle(), {1, 1, 1, 1}, 1.0f);
        for (float metallic : {0.0f, 1.0f}) {
            render_lighting(metallic);
            check_pixels(pixels, metallic);
        }
        context.render_item_snapshot = nullptr; // Remaining checks run the standalone fullscreen pass.

        scene_services.lights = {};
        shadows.clear();
        constexpr float AMBIENT_INTENSITY = 0.4f;
        tc_scene_set_ambient_srgb_color(scene.handle(), {1, 1, 1, 1}, AMBIENT_INTENSITY);
        render_lighting(0.0f);
        const Pixel ambient = pixel_at(pixels, 13, 7);
        const float ambient_weight = AMBIENT_INTENSITY * BASE_AO.a;
        print_pixel("ambient and emission, no lights", ambient);
        require(near(ambient[0], EMISSION[0] + BASE_AO.r * ambient_weight) &&
                    near(ambient[1], EMISSION[1] + BASE_AO.g * ambient_weight) &&
                    near(ambient[2], EMISSION[2] + BASE_AO.b * ambient_weight),
                "Ambient and emission did not survive an empty light and shadow list");

        // A white sky isolates the split-sum response, even for a lightmapped
        // receiver. The negative roughness tag must not discard material AO.
        tc_scene_set_skybox_type(scene.handle(), TC_SKYBOX_SOLID);
        tc_scene_set_skybox_srgb_color(scene.handle(), {1, 1, 1, 1});
        pass.environment_res = environment_pass.output_res;
        context.frame_graph_resources.emplace(pass.environment_res, &environment);
        const auto reflected = [&](float metallic, float roughness, float ao) {
            render_lighting(metallic, {0, 0, 1, roughness}, ao);
            return pixel_at(pixels, WIDTH / 2, HEIGHT / 2);
        };
        const auto metal = reflected(1, 0.04f, 1);
        const auto mapped = reflected(1, -0.04f, 1);
        const auto half = reflected(1, -0.04f, 0.5f);
        const auto dark = reflected(1, -0.04f, 0);
        const auto rough = reflected(1, 1, 1);
        for (size_t c = 0; c < 3; ++c) {
            require(metal[c] > EMISSION[c] + 0.09f && near(metal[c], mapped[c]),
                    "Lightmapped metal lost its reflection or received diffuse IBL twice");
            require(near(dark[c], EMISSION[c]) && near(half[c], 0.5f * (mapped[c] + EMISSION[c])),
                    "AO must scale reflected light once and preserve HDR emission");
            require(metal[c] > rough[c] + 0.04f, "Roughness did not filter the metal response");
        }
        const auto dielectric = reflected(0, 0.04f, 1);
        const auto baked = reflected(0, -0.04f, 1);
        require(near(dielectric[0] - baked[0], BASE_AO.r * 0.96f * AMBIENT_INTENSITY),
                "A lightmap must replace just the diffuse sky term");
        tc_scene_set_skybox_srgb_color(scene.handle(), {0, 0, 0, 1});
        const auto black = reflected(1, 0.04f, 1);
        require(near(black[0], EMISSION[0]), "Sky change left stale specular light");

        // A linear red-to-black upper hemisphere has cosine-weighted
        // mean 2/3 when seen from the north pole. Check the south pole
        // independently. The final roughness must still distinguish them.
        tc_scene_set_skybox_type(scene.handle(), TC_SKYBOX_GRADIENT);
        tc_scene_set_skybox_top_srgb_color(scene.handle(), {1, 0, 0, 1});
        tc_scene_set_skybox_horizon_srgb_color(scene.handle(), {0, 0, 0, 1});
        tc_scene_set_skybox_bottom_srgb_color(scene.handle(), {0, 0, 1, 1});
        tc_scene_set_skybox_top_exponent(scene.handle(), 1);
        tc_scene_set_skybox_bottom_exponent(scene.handle(), 1);
        auto axial = create_camera();
        axial.position.z = -100;
        context.view.primary = axial;
        render_lighting(1, {0, 0, -1, 1}, 1);
        const auto south = pixel_at(pixels, WIDTH / 2, HEIGHT / 2);
        axial.position.z = 100;
        context.view.primary = axial;
        const auto north = reflected(1, 1, 1);
        require(near(north[0] - EMISSION[0], (rough[0] - EMISSION[0]) * (2.0f / 3.0f)) &&
                    near(south[2] - EMISSION[2], (rough[2] - EMISSION[2]) * (2.0f / 3.0f)) &&
                    near(north[2], EMISSION[2]) && near(south[0], EMISSION[0]),
                "The roughest metal lost the direction of the gradient sky");
        const auto diffuse_north = reflected(0, 0.04f, 1);
        const auto mapped_north = reflected(0, -0.04f, 1);
        require(near(diffuse_north[0] - mapped_north[0], BASE_AO.r * 0.96f * AMBIENT_INTENSITY * (2.0f / 3.0f)),
                "Incorrect cosine-weighted diffuse irradiance");
        tc_scene_set_skybox_top_exponent(scene.handle(), 2);
        const auto quadratic = reflected(1, 1, 1);
        require(near(quadratic[0] - EMISSION[0], (rough[0] - EMISSION[0]) * 0.5f),
                "Gradient exponent did not invalidate the sky filter");
        // Rotating a tilted receiver about Z leaves the reflection height
        // unchanged. The octahedron's former axes must not leave bright arcs.
        for (const float r : {0.08f, 0.22f, 0.4f, 0.6f, 0.87f}) {
            render_lighting(1, {0.5f, 0, 0.8660254f, r}, 1);
            const auto axis = pixel_at(pixels, WIDTH / 2, HEIGHT / 2);
            render_lighting(1, {0.3535534f, 0.3535534f, 0.8660254f, r}, 1);
            const auto diagonal = pixel_at(pixels, WIDTH / 2, HEIGHT / 2);
            require(std::abs(axis[0] - diagonal[0]) < 0.001f && near(axis[2], diagonal[2]),
                    "Gradient reflection changed with azimuth");
        }

        // Draw the same sky directly. Translating the camera must not tilt the horizon.
        tc_scene_set_skybox_horizon_srgb_color(scene.handle(), {0, 1, 0, 1});
        auto& camera = context.view.primary.emplace();
        camera.position.z = 50;
        camera.view(3, 2) = -camera.position.z;
        camera.projection = termin::Mat44::perspective(std::numbers::pi / 2, double(WIDTH) / HEIGHT, 0.1, 100);
        termin::SkyBoxPass sky("empty", "color_hdr");
        render_context.begin_frame();
        sky.execute(context);
        render_context.end_frame();
        device->wait_idle();
        require(device->read_texture_rgba_float(hdr, pixels.data()), "Failed to read the skybox");
        sky.destroy();

        // With a 90 degree vertical FOV, these pixel centers look along (1, HEIGHT, ±dz).
        constexpr auto row = HEIGHT / 4;
        constexpr float dz = HEIGHT - 2 * row - 1;
        const float h = dz / std::sqrt(1.0f + HEIGHT * HEIGHT + dz * dz);
        const auto above = pixel_at(pixels, WIDTH / 2, row);
        const auto below = pixel_at(pixels, WIDTH / 2, HEIGHT - 1 - row);
        print_pixel("skybox above horizon", above);
        print_pixel("skybox below horizon", below);
        require(near(above[0], h * h) && near(above[1], 1 - h * h) && near(above[2], 0),
                "Expected quadratic red above the green horizon");
        require(near(below[0], 0) && near(below[1], 1 - h) && near(below[2], h),
                "Expected linear blue below the green horizon");

        context.view.primary = create_camera();
        context.frame_graph_resources.erase(pass.environment_res);
        pass.environment_res.clear();
        environment_pass.destroy();
        render_lighting(0);
        require(pixel_at(pixels, 13, 7) == ambient, "Disconnecting IBL did not restore scene ambient");

        // Just the probe at (1, 1, 1) sees the sky. At pixel (26,11) its
        // trilinear weight is the product of the three local coordinates.
        std::array<uint8_t, 12> grid{};
        grid[9] = 255;
        tc_sky_visibility field{grid.data(), 2, 3, 2, {0.375f, -1, 0}, 1.0f, 0, nullptr, nullptr};
        require(tc_scene_set_sky_visibility(scene.handle(), &field), "Failed to replace the probe volume");
        const float world_x = ((26.5f / WIDTH * 2 - 1) + 0.8f) * 0.5f;
        const float x = world_x - field.origin[0];
        const float y = 11.5f / HEIGHT * 2;
        const float visibility = x * y * 0.65f;
        for (int frame = 0; frame < 2; ++frame) {
            render_lighting(0.0f);
            const Pixel sampled = pixel_at(pixels, 26, 11);
            print_pixel("interpolated sky and emission", sampled);
            require(near(sampled[0], EMISSION[0] + BASE_AO.r * ambient_weight * visibility) &&
                        near(sampled[1], EMISSION[1] + BASE_AO.g * ambient_weight * visibility) &&
                        near(sampled[2], EMISSION[2] + BASE_AO.b * ambient_weight * visibility),
                    "Deferred lighting did not interpolate the sky grid in world space");
            require(near(pixel_at(pixels, 13, 7)[0], ambient[0]), "Sky occlusion leaked beyond the probe volume");
        }
        // The same corner supplies diffuse HDR light. Its weight is applied
        // once, independently of sky visibility and ambient intensity.
        std::array<float, 36> indirect{};
        constexpr std::array bounce{2.0f, 0.5f, 4.0f};
        constexpr std::array albedo{BASE_AO.r, BASE_AO.g, BASE_AO.b};
        for (size_t c = 0; c < 3; ++c)
            indirect[9 * 3 + c] = bounce[c];
        field.indirect = indirect.data();
        require(tc_scene_set_sky_visibility(scene.handle(), &field), "Failed to attach indirect light");
        indirect.fill(0.0f); // The scene owns the copy used by the first GPU upload.
        for (float metallic : {0.0f, 0.5f, 1.0f}) {
            render_lighting(metallic);
            const Pixel sampled = pixel_at(pixels, 26, 11);
            print_pixel("interpolated sky, indirect and emission", sampled);
            for (size_t c = 0; c < 3; ++c) {
                const float diffuse = bounce[c] * BASE_AO.a * (1.0f - metallic);
                require(near(sampled[c], EMISSION[c] + albedo[c] * visibility * (ambient_weight + diffuse)),
                        "Indirect light must interpolate independently and respect receiver AO, albedo and metallic");
                require(near(pixel_at(pixels, 13, 7)[c], ambient[c]), "Indirect light leaked outside the grid");
            }
        }
        // Use the exactly representable green albedo and AO (both 0.5).
        // This isolates HDR rescaling from the backend's rounding of the
        // G-buffer and output to binary16. The probe itself exceeds 65504.
        constexpr float bright = 98304.0f;
        for (size_t i = 0; i < grid.size(); ++i)
            indirect[i * 3 + 1] = bright;
        require(tc_scene_set_sky_visibility(scene.handle(), &field), "Failed to attach bright indirect light");
        render_lighting(0.0f);
        print_pixel("bright HDR indirect light", pixel_at(pixels, 26, 11));
        require(near(pixel_at(pixels, 26, 11)[1], bright * BASE_AO.g * BASE_AO.a),
                "HDR probe scale corrupted a bright value");

        // Interpolate the four RGB coefficients of a single corner, then
        // evaluate them on all six axis normals from the G-buffer.
        constexpr std::array coefficients{
            2.0f, 1.5f, 0.5f,  // DC
            1.0f, -2.0f, 0.25f, // X
            -3.0f, 1.5f, 1.0f,  // Y
            -0.5f, 1.0f, -2.0f, // Z
        };
        std::array<float, 12 * 12> sh{};
        std::copy(coefficients.begin(), coefficients.end(), sh.begin() + 9 * 12);
        field.indirect = nullptr;
        field.sh = sh.data();
        require(tc_scene_set_sky_visibility(scene.handle(), &field), "Failed to attach directional probes");
        sh.fill(0.0f); // GPU upload must read the scene-owned copy.
        for (size_t axis = 0; axis < 3; ++axis) {
            for (float sign : {-1.0f, 1.0f}) {
                std::array<float, 3> n{};
                n[axis] = sign;
                render_lighting(0.0f, {n[0], n[1], n[2], NORMAL_ROUGH.a});
                const Pixel sampled = pixel_at(pixels, 26, 11);
                print_pixel("directional diffuse sky and emission", sampled);
                // SH receivers sample half a cell in front of the surface.
                // The bright corner lies at y=1 on a three-row grid.
                const float weight = std::clamp(x + 0.5f * n[0], 0.0f, 1.0f) *
                                     (1.0f - std::abs(y + 0.5f * n[1] - 1.0f)) *
                                     std::clamp(0.65f + 0.5f * n[2], 0.0f, 1.0f);
                for (size_t c = 0; c < 3; ++c) {
                    const float diffuse = std::max(0.0f, coefficients[c] + sign * coefficients[(axis + 1) * 3 + c]);
                    const float expected = EMISSION[c] + albedo[c] * weight * (ambient_weight + diffuse * BASE_AO.a);
                    require(near(sampled[c], expected), "Incorrect SH interpolation, direction or negative clamp");
                    require(near(pixel_at(pixels, 13, 7)[c], ambient[c]), "Directional light leaked outside the grid");
                }
            }
        }
        // A *negative* coefficient determines the HDR scale in this channel.
        // It must survive transport even though the opposite normal evaluates to zero.
        for (size_t i = 0; i < grid.size(); ++i)
            sh[i * 12 + 10] = -bright;
        require(tc_scene_set_sky_visibility(scene.handle(), &field), "Failed to attach signed HDR probes");
        render_lighting(0.0f, {0.0f, 0.0f, -1.0f, NORMAL_ROUGH.a});
        require(near(pixel_at(pixels, 26, 11)[1], bright * BASE_AO.g * BASE_AO.a),
                "Negative HDR coefficient was lost during SH packing");
        render_lighting(0.0f);
        require(near(pixel_at(pixels, 26, 11)[1], EMISSION[1] + BASE_AO.g * ambient_weight * x * y),
                "Negative SH result was not clamped to zero");
        field.sh = nullptr;
        require(tc_scene_set_sky_visibility(scene.handle(), &field), "Failed to restore visibility-only probes");
        render_lighting(0.0f);
        const Pixel restored = pixel_at(pixels, 26, 11);
        for (size_t c = 0; c < 3; ++c)
            require(near(restored[c], EMISSION[c] + albedo[c] * ambient_weight * visibility),
                    "Replacing an RGBA16F grid with R8 retained indirect light");
        ThinWallProbes wall;
        const float local_x = (world_x + 1.0f) * 0.5f;
        const std::array diffuse{0.5f * local_x, 0.25f, 0.0f};
        for (bool lit : {false, true}) {
            const auto probes = wall.field(0.65f, lit ? 0.52f : 0.48f);
            require(tc_scene_set_sky_visibility(scene.handle(), &probes), "Failed to attach thin-wall probes");
            render_lighting(0.0f);
            const Pixel sampled = pixel_at(pixels, 26, 11);
            print_pixel(lit ? "deferred lit side" : "deferred dark side", sampled);
            for (size_t c = 0; c < 3; ++c) {
                const float light = lit ? (AMBIENT_INTENSITY + diffuse[c]) * BASE_AO.a : 0.0f;
                require(near(sampled[c], EMISSION[c] + albedo[c] * light),
                        lit ? "BSP filtering dimmed the lit side" : "BSP filtering leaked through a thin wall");
            }
        }
        LocalWallProbes local_wall;
        for (bool lit : {false, true}) {
            for (float t : {0.0f, 0.25f, 0.5f, 1.0f}) {
                const auto probes = local_wall.field(0.65f, t, lit);
                require(tc_scene_set_sky_visibility(scene.handle(), &probes), "Failed to attach a local probe volume");
                render_lighting(0.0f);
                const auto sampled = pixel_at(pixels, 26, 11);
                const float base = t * t * (3 - 2 * t);
                const std::array world{0.125f, 0.5f, 0.0f};
                for (size_t c = 0; c < 3; ++c) {
                    const float local = lit ? AMBIENT_INTENSITY + diffuse[c] : 0.0f;
                    const float expected = BASE_AO.a * (world[c] * base + local * (1 - base));
                    require(near(sampled[c], EMISSION[c] + albedo[c] * expected),
                            "Deferred local probe fade lost a BSP mask or sampled the wrong atlas rows");
                }
            }
        }
        // A grazing reconstruction error can put this receiver 60 micrometres
        // into the wall. It is below the depth uncertainty for this projection
        // (dZ / dDepth = 250), but above the ordinary grid tie-break offset.
        auto distant = create_camera();
        distant.projection(2, 2) = 0.005;
        distant.projection(3, 2) = -0.00325;
        context.view.primary = distant;
        const auto boundary = wall.field(0.65f, 0.50497f);
        require(tc_scene_set_sky_visibility(scene.handle(), &boundary), "Failed to attach boundary probes");
        render_lighting(0.0f, {0.0f, 0.0f, -1.0f, NORMAL_ROUGH.a});
        require(near(pixel_at(pixels, 26, 11)[0], EMISSION[0] + BASE_AO.r * BASE_AO.a * (AMBIENT_INTENSITY + diffuse[0])),
                "Deferred depth uncertainty selected the interior side of the BSP wall");
        context.view.primary = create_camera();
        BiasRampProbes ramp;
        for (float z : {0.498f, 0.502f}) {
            const auto probes = ramp.field(0.65f, z);
            require(tc_scene_set_sky_visibility(scene.handle(), &probes), "Failed to attach bias ramp");
            render_lighting(0.0f);
            const Pixel sampled = pixel_at(pixels, 26, 11);
            for (size_t c = 0; c < 2; ++c)
                require(near(sampled[c], EMISSION[c] + albedo[c] * BASE_AO.a * 0.6f),
                        "Discontinuous bias at masked cell boundary");
        }
        require(tc_scene_set_sky_visibility(scene.handle(), nullptr), "Failed to detach the probe volume");
        render_lighting(0.0f);
        require(near(pixel_at(pixels, 26, 11)[0], ambient[0]), "Detached probes continued to shade the scene");

        if (device->capabilities().supports_sample_shading) {
            // Cover half the viewport with a triangle. Its diagonal cuts across
            // pixels, so a sample-zero fetch or a pre-lighting depth resolve
            // would produce only pure emission and pure sky.
            const auto depth4 = create_texture(*device, tgfx::PixelFormat::D32F, depth_usage, WIDTH, HEIGHT, 4);
            const auto hdr4 = create_texture(*device, tgfx::PixelFormat::RGBA16F,
                                             tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopySrc,
                                             WIDTH, HEIGHT, 4);
            context.tex2_depth_reads["scene_depth"] = depth4;
            context.tex2_writes["color_hdr"] = hdr4;
            render_context.begin_frame();
            tgfx::RenderPassDesc geometry;
            geometry.has_depth = true;
            geometry.depth.texture = depth4;
            geometry.depth.clear_depth = 1.0f;
            const std::array colors{BASE_AO, NORMAL_ROUGH, termin::LinearColor{0, EMISSION[0], EMISSION[1], EMISSION[2]}};
            for (size_t i = 0; i < colors.size(); ++i) {
                auto& handle = context.tex2_reads.at(COLOR_INPUT_NAMES[i]);
                device->destroy(handle);
                handle = create_texture(*device, tgfx::PixelFormat::RGBA16F, color_input_usage, WIDTH, HEIGHT, 4);
                tgfx::ColorAttachmentDesc attachment;
                attachment.texture = handle;
                attachment.clear_color = colors[i];
                geometry.colors.push_back(attachment);
            }
            require(render_context.begin_pass(geometry), "Failed to clear MSAA G-buffer");
            render_context.end_pass();
            geometry.colors.clear();
            require(render_context.begin_pass(geometry), "Failed to begin MSAA depth pass");
            render_context.set_viewport(0, 0, WIDTH, HEIGHT);
            render_context.set_depth_test(true);
            render_context.set_depth_write(true);
            render_context.set_depth_func(tgfx::CompareOp::Less);
            render_context.set_cull(tgfx::CullMode::None);
            render_context.clear_resource_bindings();
            render_context.bind_shader(render_context.fsq_vertex_shader(), depth_fragment);
            constexpr float triangle[] = {-1, -1, 0, 0, 1, -1, 1, 0, -1, 1, 0, 1};
            render_context.draw_transient_arrays(triangle, sizeof(triangle), 3,
                                                 tgfx::RenderContext2::fullscreen_quad_vertex_layout_desc(),
                                                 tgfx::PrimitiveTopology::TriangleList);
            render_context.end_pass();
            pass.execute(context);
            render_context.blit(hdr4, hdr);
            render_context.end_frame();
            device->wait_idle();
            require(device->read_texture_rgba_float(hdr, pixels.data()), "Failed to read resolved lighting");
            require(near(pixel_at(pixels, 4, 4)[3], 1.0f) && near(pixel_at(pixels, 4, HEIGHT - 2)[3], BACKGROUND.a),
                    "Deferred MSAA reads vertically flipped texels");
            std::array<int, 5> coverage{};
            for (size_t i = 0; i < pixels.size(); i += 4) {
                const float alpha = pixels[i + 3];
                const int count = static_cast<int>(std::round(4 * (alpha - BACKGROUND.a) / (1 - BACKGROUND.a)));
                require(count >= 0 && count <= 4 && near(alpha, BACKGROUND.a + count * (1 - BACKGROUND.a) / 4),
                        "Resolved alpha is not a four-sample coverage");
                ++coverage[count];
            }
            require(coverage[0] && coverage[4] && coverage[1] + coverage[2] + coverage[3] > 0,
                    "Deferred MSAA lost partial coverage at a triangle edge");
            // Compare the same four samples against an equivalent unsplit lamp.
            auto point = create_lights()[1];
            point.range = 4;
            auto draw_msaa = [&] {
                render_context.begin_frame();
                pass.execute(context);
                render_context.blit(hdr4, hdr);
                render_context.end_frame();
                device->wait_idle();
                require(device->read_texture_rgba_float(hdr, pixels.data()), "Failed to read MSAA light sum");
                return pixel_at(pixels, 4, 4)[1];
            };
            scene_services.lights = {&point, 1};
            const float reference = draw_msaa();
            point.intensity /= 40;
            std::vector<termin::Light> lamps(40, point);
            for (size_t i = 0; i < lamps.size(); ++i) lamps[i].stable_id = i + 1;
            termin::ViewLightHistory history;
            auto plan = termin::plan_view_lighting(lamps, context.view, true, 16, history);
            scene_services.lights = plan.lights;
            scene_services.view_lighting = &plan;
            require(plan.clusters.enabled && reference > ambient[1] + 0.025f && near(draw_msaa(), reference),
                    "Deferred MSAA clustered lighting differs from the reference");
            if (backend == tgfx::BackendType::Vulkan) {
                plan.clusters.words.fill(0);
                require(near(draw_msaa(), ambient[1]), "Deferred MSAA ignored the cluster mask");
            }
            scene_services.view_lighting = nullptr;
            scene_services.lights = {};
            tc_scene_set_skybox_type(scene.handle(), TC_SKYBOX_SOLID);
            tc_scene_set_skybox_srgb_color(scene.handle(), {0, 1, 0, 1});
            pass.environment_res = environment_pass.output_res;
            context.frame_graph_resources.emplace(pass.environment_res, &environment);
            render_context.begin_frame();
            environment_pass.execute(context);
            render_context.end_frame();
            require(draw_msaa() > EMISSION[1] + 0.05f && near(pixel_at(pixels, 4, 4)[0], EMISSION[0]),
                    "MSAA must use the green environment on covered samples");
            require(near(pixel_at(pixels, 4, HEIGHT - 2)[1], BACKGROUND.g),
                    "IBL modified the uncovered background");
            context.frame_graph_resources.erase(pass.environment_res);
            pass.environment_res.clear();
            environment_pass.destroy();
            device->destroy(depth4);
            device->destroy(hdr4);
        }
        pass.destroy();
        scene.destroy();
        device->destroy(hdr);
        device->destroy(shadow_depth);
        device->destroy(scene_depth);
        for (const auto& [name, handle] : context.tex2_reads) {
            device->destroy(handle);
        }
    }

} // namespace

int main(int argc, char** argv) {
    tgfx::BackendType backend = tgfx::BackendType::Vulkan;
    if (argc == 2 && std::string_view(argv[1]) == "--opengl") {
        backend = tgfx::BackendType::OpenGL;
    } else if (argc == 2 && std::string_view(argv[1]) == "--d3d11") {
        backend = tgfx::BackendType::D3D11;
    } else if (argc != 1) {
        std::fprintf(stderr, "Usage: %s [--opengl | --d3d11]\n", argv[0]);
        return 1;
    }
    std::printf("--- StandardDeferredLightingPass %s pixel smoke ---\n", backend_label(backend));
    if (!tgfx::backend_is_compiled(backend)) {
        std::printf("%s backend not compiled, skipping test\n", backend_label(backend));
        return 0;
    }

    tc_shader_init();
    termin::register_builtin_render_pass_types();
    termin::EnvironmentLightingPass::register_type();
    termin::SkyBoxPass::register_type();
    tc_scene_ext_registry_init();
    tc_scene_render_state_extension_init();
    tc_scene_pool_init();
    int result = 0;
    try {
        run_smoke(backend);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Deferred lighting pixel smoke failed: %s\n", error.what());
        result = 1;
    }
    tc_scene_pool_shutdown();
    tc_baked_lighting_shutdown();
    tc_scene_ext_registry_shutdown();
    tc_shader_shutdown();
    return result;
}

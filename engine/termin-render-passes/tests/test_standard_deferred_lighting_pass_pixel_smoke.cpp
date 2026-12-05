#include <termin/lighting/shadow.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/scene_render_services.hpp>
#include <termin/render/standard_deferred_lighting_pass.hpp>
#include <termin/tc_scene.hpp>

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
#include <termin_scene/internal/tc_scene_extension_registry.h>
}

#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <memory>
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
                                       uint32_t height = HEIGHT) {
        tgfx::TextureDesc desc;
        desc.width = width;
        desc.height = height;
        desc.format = format;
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

    void clear_color_inputs(termin::ExecuteContext& context, float metallic) {
        const termin::LinearColor metal_emit{metallic, EMISSION[0], EMISSION[1], EMISSION[2]};
        const std::array input_colors{BASE_AO, NORMAL_ROUGH, metal_emit, BACKGROUND};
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

    void check_shader_contract() {
        const auto* shader = tc_shader_get(tc_shader_find("termin-engine-standard-deferred-lighting"));
        require(shader != nullptr, "Deferred lighting did not register its built-in shader");
        const auto* lighting = tc_shader_find_resource_binding(shader, "lighting");
        require(lighting && lighting->scope == TC_SHADER_RESOURCE_SCOPE_PASS,
                "Deferred lights must use the pass-owned lighting block");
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
        const auto lights = create_lights();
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
        auto* depth_shader = tc_shader_get(depth_shader_handle);
        tgfx::ShaderHandle depth_fragment;
        require(depth_shader && termin::tc_shader_ensure_tgfx2(depth_shader, device.get(), nullptr, &depth_fragment) &&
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
        const auto render_lighting = [&](float metallic) {
            render_context.begin_frame();
            clear_color_inputs(context, metallic);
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
        check_shader_contract();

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
    tc_scene_ext_registry_shutdown();
    tc_shader_shutdown();
    return result;
}

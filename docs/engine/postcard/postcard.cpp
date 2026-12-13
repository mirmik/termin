#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <termin/engine/engine_core.hpp>
#include <termin/image/image_decode.hpp>
#include <termin/platform/offscreen_render_surface.hpp>
#include <termin/render/render_engine.hpp>
#include <termin/runtime/runtime_package.hpp>
#include <termin/scene/tc_scene_render_ext.hpp>
#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/graphics_host.hpp>
#include <tgfx2/i_render_device.hpp>

namespace rt = termin::runtime;

std::shared_ptr<rt::RuntimePackageReader> open_package(const std::string& path) {
    if (std::filesystem::is_directory(path)) {
        return rt::open_runtime_package_directory(path);
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("cannot open " + path);
    auto bytes = std::make_shared<std::vector<std::uint8_t>>(
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    return rt::open_runtime_package_blob(std::move(bytes), path);
}

void shaders(termin::RenderEngine& renderer, const rt::ShaderRuntimeConfiguration& settings) {
    tgfx::set_builtin_shader_root(settings.builtin_shader_root.c_str());
    termin::ShaderArtifactResolver::ReadCallback read_artifact;
    if (auto provider = settings.resource_provider) {
        auto read = [provider](std::string_view path, auto& output) {
            if (!provider->contains(path)) return false;
            const auto bytes = provider->read(path);
            output.assign(bytes.view().begin(), bytes.view().end());
            return true;
        };
        tgfx::set_builtin_shader_read_callback(read);
        read_artifact = read;
    }
    renderer.configure_shader_artifacts(settings.artifact_root, settings.cache_root,
                                        settings.compiler_path, false, std::move(read_artifact));
}

void write_png(tgfx::IRenderDevice& device, tc_display_handle display, const char* path) {
    device.wait_idle();
    const tgfx::TextureHandle texture{tc_display_get_color_texture_id(display)};
    if (!texture) throw std::runtime_error("missing display texture");
    const auto desc = device.texture_desc(texture);
    if (!desc.width || !desc.height) throw std::runtime_error("empty display");
    const auto count = std::size_t(desc.width) * desc.height * 4;
    std::vector<float> rgba(count);
    if (!device.read_texture_rgba_float(texture, rgba.data())) {
        throw std::runtime_error("cannot read display texture");
    }
    std::vector<std::uint8_t> pixels(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (!std::isfinite(rgba[i])) throw std::runtime_error("non-finite display sample");
        float c = std::clamp(rgba[i], 0.f, 1.f);
        if (i % 4 != 3) {
            c = c <= .0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.f / 2.4f) - .055f;
        }
        pixels[i] = static_cast<std::uint8_t>(std::lround(255 * c));
    }
    auto png = termin::image::encode_png_rgba8(pixels, desc.width, desc.height);
    if (png.empty()) throw std::runtime_error("empty PNG");
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(png.data()), png.size());
    out.close();
    if (!out) throw std::runtime_error("cannot write image");
}

struct Frame {
    rt::RuntimePackageLoadResult package;
    tc_display_handle display = TC_DISPLAY_HANDLE_INVALID;

    Frame() = default;
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;

    ~Frame() {
        tgfx::set_builtin_shader_read_callback({});
        tgfx::set_builtin_shader_root(nullptr);
        package.destroy();
        if (tc_display_alive(display) && !tc_display_free(display)) {
            std::cerr << "cannot release display\n";
        }
    }
};

void render(tgfx::GraphicsHost& graphics, const std::string& source, const char* output,
            int width, int height) {
    const auto limit = graphics.device().capabilities().max_texture_dimension_2d;
    if (std::uint32_t(std::max(width, height)) > limit) {
        throw std::runtime_error("requested size exceeds device limit");
    }
    // The engine must release its pipelines before Frame releases the package.
    Frame frame;
    rt::RuntimePackageLoadOptions options;
    options.scene_extensions = termin::default_scene_extension_ids();
    rt::RuntimePackageLoader loader;
    frame.package = loader.load(open_package(source), options);
    const auto& package = frame.package;
    if (!package.ok) throw std::runtime_error(package.message);
    if (package.scenes.size() != 1) throw std::runtime_error("expected a single scene");
    if (package.world_controller) throw std::runtime_error("this example has no game modules");

    termin::EngineCore engine;
    auto& manager = engine.rendering_manager;
    manager.render_engine()->set_graphics_host(graphics);
    shaders(*manager.render_engine(), package.shader_runtime);
    auto& scenes = engine.scene_manager;
    std::string error;
    if (!scenes.configure_entity_classification(package.layer_names, package.flag_names, &error)) {
        throw std::runtime_error(error);
    }
    const termin::SceneKey entry(package.entry_scene_identity, termin::SceneRole::Runtime);
    const auto handle = package.scene.handle();
    if (!scenes.register_scene(entry, handle) || !scenes.set_mode(entry, TC_SCENE_MODE_STOP)) {
        throw std::runtime_error("cannot register entry scene");
    }
    manager.set_display_factory([&](const std::string& name) {
        if (tc_display_alive(frame.display)) throw std::runtime_error("expected a single display");
        frame.display = termin::create_offscreen_display(&graphics.device(), width, height, name.c_str());
        if (!tc_display_alive(frame.display)) throw std::runtime_error("cannot create display");
        return frame.display;
    });
    if (manager.attach_scene_full(handle).empty()) throw std::runtime_error("no viewports");
    scenes.request_render();
    if (!engine.tick_and_render(0.0)) throw std::runtime_error("no frame");
    write_png(graphics.device(), frame.display, output);
    if (!engine.shutdown()) throw std::runtime_error("engine shutdown failed");
}

bool dimension(std::string_view text, int& value) {
    const auto end = text.data() + text.size();
    const auto [p, ec] = std::from_chars(text.data(), end, value);
    return ec == std::errc{} && p == end && value > 0;
}

int main(int argc, char** argv) {
    int width = 960, height = 540;
    if (argc != 3 && (argc != 5 || !dimension(argv[3], width) || !dimension(argv[4], height))) {
        std::cerr << "usage: postcard <package directory or blob> <output.png> [width height]\n";
        return 2;
    }
    try {
        termin::bootstrap::bootstrap_runtime();
        auto graphics = tgfx::GraphicsHost::create_isolated(tgfx::BackendType::Vulkan);
        if (!graphics) throw std::runtime_error("cannot create Vulkan host");
        render(*graphics, argv[1], argv[2], width, height);
        graphics->close();
    } catch (const std::exception& e) {
        std::cerr << "postcard: " << e.what() << '\n';
        termin::bootstrap::shutdown_runtime();
        return 1;
    }
    termin::bootstrap::shutdown_runtime();
}

#include <termin/gui_native/native_widget.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/scene_render_services.hpp>
#include <termin/render/ui_widget_pass.hpp>
#include <termin/tc_scene.hpp>
#include <termin/ui/ui_component.hpp>

#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/descriptors.hpp>
#include <tgfx2/device_factory.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <termin/ui/tc_scene_ui_document_capability.h>

namespace {

    constexpr std::uint32_t kWidth = 48;
    constexpr std::uint32_t kHeight = 32;
    constexpr std::uint32_t kResizedWidth = 40;
    constexpr std::uint32_t kResizedHeight = 28;

    bool existing_file(const std::filesystem::path& path) {
        std::error_code error;
        return std::filesystem::is_regular_file(path, error);
    }

    void configure_shader_artifacts(const char* argv0, const std::filesystem::path& root) {
        std::vector<std::filesystem::path> candidates;
        if (const char* configured = std::getenv("TERMIN_SHADERC")) {
            if (configured[0] != '\0') {
                candidates.emplace_back(configured);
            }
        }
        if (argv0 && argv0[0] != '\0') {
            std::error_code error;
            const std::filesystem::path executable_directory = std::filesystem::absolute(argv0, error).parent_path();
            if (!error) {
                candidates.push_back(executable_directory / "termin_shaderc");
            }
        }
        if (const char* sdk = std::getenv("TERMIN_SDK")) {
            if (sdk[0] != '\0') {
                candidates.push_back(std::filesystem::path(sdk) / "bin" / "termin_shaderc");
            }
        }
        candidates.push_back(std::filesystem::current_path() / "sdk" / "bin" / "termin_shaderc");
        for (const auto& candidate : candidates) {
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
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    };

    class RedCornerWidget final : public termin::gui_native::NativeWidget {
    public:
        void paint(tc_ui_document_handle, tc_ui_paint_context* painter) override {
            tc_ui_painter_fill_rect(painter,
                                    tc_ui_rect{0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight)},
                                    tc_ui_srgb_color{0.0f, 0.0f, 0.0f, 0.0f});
            tc_ui_painter_fill_rect(
                painter, tc_ui_rect{0.0f, 0.0f, 12.0f, 12.0f}, tc_ui_srgb_color{0.9f, 0.05f, 0.05f, 1.0f});
        }
    };

    struct ProbeDocument {
        tc_ui_document_handle handle = tc_ui_document_create();
        termin::gui_native::TcDocument document{handle};

        ProbeDocument() {
            const tc_widget_handle root = document.adopt(new RedCornerWidget());
            if (tc_widget_handle_is_invalid(root) || !tc_ui_document_add_root(handle, root)) {
                throw std::runtime_error("failed to create UIWidgetPass probe document");
            }
        }

        ~ProbeDocument() {
            if (tc_ui_document_is_valid(handle)) {
                tc_ui_document_destroy(handle);
            }
        }
    };

    class ProbeUiComponent final : public termin::CxxComponent {
    public:
        explicit ProbeUiComponent(termin::gui_native::TcDocument document)
            : CxxComponent("ProbeUiComponent"),
              document_(document) {
            if (!tc_scene_ui_document_capability_attach(tc_component_ptr(), &kVtable, this)) {
                throw std::runtime_error("failed to attach probe scene UI capability");
            }
        }

    private:
        static bool get_snapshot(tc_component* component, tc_scene_ui_document_snapshot* out_snapshot) {
            auto* base = termin::CxxComponent::from_tc(component);
            auto* self = dynamic_cast<ProbeUiComponent*>(base);
            if (!self || !out_snapshot) {
                return false;
            }
            out_snapshot->document = self->document_.handle();
            out_snapshot->priority = 10;
            return self->document_.valid();
        }

        static constexpr tc_scene_ui_document_vtable kVtable{
            .get_snapshot = get_snapshot,
        };
        termin::gui_native::TcDocument document_;
    };

    bool looks_green(const float pixel[4]) {
        return pixel[0] < 0.2f && pixel[1] > 0.65f && pixel[2] < 0.2f && pixel[3] > 0.9f;
    }

    bool looks_red(const float pixel[4]) {
        return pixel[0] > 0.65f && pixel[1] < 0.2f && pixel[2] < 0.2f && pixel[3] > 0.9f;
    }

    void render(tgfx::IRenderDevice& device,
                tgfx::RenderContext2& render_context,
                termin::UIWidgetPass& pass,
                termin::TcSceneRef scene,
                tgfx::TextureHandle input,
                tgfx::TextureHandle output,
                int width,
                int height,
                termin::LinearColor background) {
        render_context.begin_frame();
        render_context.begin_pass(input, {}, &background, 1.0f, false);
        render_context.end_pass();

        termin::ExecuteContext ctx;
        ctx.ctx2 = &render_context;
        const termin::SceneRenderServices scene_services(scene);
        termin::RenderExecutionCapabilities capabilities;
        capabilities.add(scene_services);
        ctx.capabilities = &capabilities;
        ctx.render_rect = {
            0,
            0,
            width,
            height,
        };
        ctx.tex2_reads.emplace(pass.input_res, input);
        ctx.tex2_writes.emplace(pass.output_res, output);
        pass.execute(ctx);
        render_context.end_frame();
        device.wait_idle();
    }

    bool render_and_check(tgfx::IRenderDevice& device,
                          tgfx::RenderContext2& render_context,
                          termin::UIWidgetPass& pass,
                          termin::TcSceneRef scene,
                          tgfx::TextureHandle input,
                          tgfx::TextureHandle output,
                          int width,
                          int height,
                          std::uint32_t outside_x,
                          std::uint32_t outside_y) {
        render(device, render_context, pass, scene, input, output, width, height, {0.05f, 0.8f, 0.1f, 1.0f});
        float inside[4]{};
        float outside[4]{};
        return device.read_pixel_rgba8(output, 4, 4, inside) &&
               device.read_pixel_rgba8(output, outside_x, outside_y, outside) && looks_red(inside) &&
               looks_green(outside);
    }

    constexpr int kFontColumnWidth = 160;
    constexpr int kFontProbeWidth = kFontColumnWidth * 2;
    constexpr int kLabelHeight = 56;
    constexpr int kButtonHeight = 40;
    constexpr int kFontProbeHeight = kLabelHeight + kButtonHeight;
    constexpr int kTextSize = 24;
    // UTF-8 "Фронт волны". At this size the bundled fonts measure 115 and 130 px.
    constexpr char kRoleText[] = "\xd0\xa4\xd1\x80\xd0\xbe\xd0\xbd\xd1\x82 "
                                 "\xd0\xb2\xd0\xbe\xd0\xbb\xd0\xbd\xd1\x8b";

    std::string font_probe_script() {
        std::string source = "uiscript: 2\nroot:\n  type: termin.gui.HStack\n  children:\n";
        for (const char* role : {"body", "title"}) {
            source += R"(    - type: termin.gui.VStack
      basis: 160
      children:
        - type: termin.gui.HStack
          basis: 56
          children:
            - type: termin.gui.Label
              basis: 122
              wrap: word
              text: )";
            source += kRoleText;
            source += "\n              font_role: ";
            source += role;
            source += R"(
        - type: termin.gui.Button
          basis: 40
          text: )";
            source += kRoleText;
            source += "\n          font_role: ";
            source += role;
            source += '\n';
        }
        return source;
    }

    struct FontColumnPixels {
        int first_line = 0;
        int second_line = 0;
        int button_left = kFontColumnWidth;
        int button_right = -1;

        bool centered_button() const {
            return button_right - button_left > 80 &&
                   std::abs(button_left + button_right - (kFontColumnWidth - 1)) <= 6;
        }
    };

    FontColumnPixels inspect_column(const std::vector<float>& pixels, int column) {
        FontColumnPixels result;
        for (int y = 0; y < kFontProbeHeight; ++y) {
            for (int x = 0; x < kFontColumnWidth; ++x) {
                if (pixels[4 * (y * kFontProbeWidth + column * kFontColumnWidth + x)] <= 0.5f)
                    continue;
                if (y < kTextSize) {
                    ++result.first_line;
                } else if (y < kLabelHeight) {
                    ++result.second_line;
                } else {
                    result.button_left = std::min(result.button_left, x);
                    result.button_right = std::max(result.button_right, x);
                }
            }
        }
        return result;
    }

    bool check_font_roles(tgfx::IRenderDevice& device, tgfx::RenderContext2& context) {
        using namespace termin::gui_native;
        const auto asset = TcUiDocumentAsset::declare_source(
            "ui-widget-pass-font-roles", "UI Font Roles", "UI/font-roles.uiscript",
            font_probe_script());
        auto scene = termin::TcSceneRef::create("ui-widget-pass-font-roles");
        auto entity = scene.create_entity("Fonts");
        auto* component = new termin::UIComponent();
        entity.add_component(component);
        if (!asset.valid() || !component->set_ui_layout_uuid(asset.uuid())) {
            std::fprintf(stderr, "Failed to construct UIComponent for font roles\n");
            scene.destroy();
            return false;
        }
        auto document = component->document();
        auto theme = document.theme();
        theme.roles[TC_UI_STYLE_LABEL].base.font_size = kTextSize;
        theme.roles[TC_UI_STYLE_BUTTON].base.font_size = kTextSize;
        if (!document.set_theme(theme)) {
            std::fprintf(stderr, "Failed to set UI font probe theme\n");
            scene.destroy();
            return false;
        }

        const auto target = device.create_texture(tgfx::TextureDesc{
            .width = kFontProbeWidth,
            .height = kFontProbeHeight,
            .format = tgfx::PixelFormat::RGBA8_UNorm,
            .usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopySrc,
        });
        if (!target) {
            std::fprintf(stderr, "Failed to create UI font probe target\n");
            scene.destroy();
            return false;
        }
        termin::UIWidgetPass pass("input", "output");
        const std::string default_font = TERMIN_RENDER_PASSES_REPOSITORY_ROOT
            "/termin-thirdparty/harfbuzz/test/api/fonts/OpenSans-Regular.ttf";
        pass.font_path = default_font;
        const auto capture = [&](std::vector<float>& pixels) {
            render(device, context, pass, scene, target, target, kFontProbeWidth, kFontProbeHeight, {0, 0, 0, 1});
            pixels.resize(kFontProbeWidth * kFontProbeHeight * 4);
            return device.read_texture_rgba_float(target, pixels.data());
        };
        std::vector<float> default_pixels, role_pixels, reset_pixels;
        const bool default_read = capture(default_pixels);
        pass.body_font_path = default_font;
        pass.title_font_path = TERMIN_RENDER_PASSES_REPOSITORY_ROOT
            "/termin-thirdparty/recastnavigation/RecastDemo/Contrib/imgui/misc/fonts/DroidSans.ttf";
        pass.font_path = pass.title_font_path;
        const bool roles_read = capture(role_pixels);
        tc_ui_text_metrics body{}, title{}, small{};
        const bool measured = tc_ui_document_measure_text_with_role(
                                  document.handle(), kRoleText, sizeof(kRoleText) - 1, kTextSize, TC_UI_FONT_BODY, &body) &&
                              tc_ui_document_measure_text_with_role(
                                  document.handle(), kRoleText, sizeof(kRoleText) - 1, kTextSize, TC_UI_FONT_TITLE, &title) &&
                              tc_ui_document_measure_text_with_role(
                                  document.handle(), kRoleText, sizeof(kRoleText) - 1, kTextSize, TC_UI_FONT_SMALL, &small);
        pass.font_path = default_font;
        pass.body_font_path.clear();
        pass.title_font_path.clear();
        const bool reset_read = capture(reset_pixels);
        pass.destroy();
        device.destroy(target);
        scene.destroy();

        const auto default_body = inspect_column(default_pixels, 0);
        const auto default_title = inspect_column(default_pixels, 1);
        const auto body_role = inspect_column(role_pixels, 0);
        const auto title_role = inspect_column(role_pixels, 1);
        const bool ok = default_read && roles_read && reset_read && measured &&
                        body.width < 122 && title.width > 122 && small.width == title.width &&
                        default_body.first_line > 50 && default_body.first_line == default_title.first_line &&
                        default_body.second_line == 0 && default_title.second_line == 0 &&
                        default_body.centered_button() && default_title.centered_button() &&
                        body_role.first_line == default_body.first_line && body_role.second_line == 0 &&
                        title_role.first_line > 50 && title_role.second_line > 50 &&
                        body_role.centered_button() && title_role.centered_button() &&
                        title_role.button_right - title_role.button_left > body_role.button_right - body_role.button_left + 8 &&
                        default_pixels == reset_pixels;
        if (!ok) {
            std::fprintf(stderr, "UI font roles failed (pixels %d/%d/%d, widths %.2f/%.2f)\n",
                         default_read, roles_read, reset_read, body.width, title.width);
            for (const auto& column : {default_body, default_title, body_role, title_role}) {
                std::fprintf(stderr, "  line pixels %d/%d, button bounds %d..%d\n",
                             column.first_line, column.second_line, column.button_left, column.button_right);
            }
        }
        return ok;
    }

} // namespace

int main(int argc, char** argv) {
    tgfx::set_builtin_shader_root(
        TERMIN_RENDER_PASSES_REPOSITORY_ROOT "/graphics/termin-graphics/resources/builtin_shaders");
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const ScopedTempDirectory artifacts{std::filesystem::temp_directory_path() /
                                        ("termin-ui-widget-pass-smoke-" + std::to_string(unique))};
    configure_shader_artifacts(argc > 0 ? argv[0] : nullptr, artifacts.path);

    std::unique_ptr<tgfx::IRenderDevice> device;
    try {
        device = tgfx::create_device(tgfx::BackendType::Vulkan);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Failed to create Vulkan device: %s\n", error.what());
        return 1;
    }

    tgfx::TextureDesc description{};
    description.width = kWidth;
    description.height = kHeight;
    description.format = tgfx::PixelFormat::RGBA8_UNorm;
    description.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopySrc | tgfx::TextureUsage::CopyDst;
    const tgfx::TextureHandle input = device->create_texture(description);
    const tgfx::TextureHandle output = device->create_texture(description);
    if (!input || !output) {
        std::fprintf(stderr, "Failed to create UIWidgetPass smoke textures\n");
        return 1;
    }

    ProbeDocument document;
    termin::TcSceneRef scene = termin::TcSceneRef::create("ui-widget-pass-pixel-smoke");
    termin::Entity entity = scene.create_entity("UI");
    entity.add_component(new ProbeUiComponent(document.document));

    tgfx::PipelineCache cache(*device);
    tgfx::RenderContext2 render_context(*device, cache);
    termin::UIWidgetPass pass("input", "output");
    const bool distinct_ok =
        render_and_check(*device, render_context, pass, scene, input, output, kWidth, kHeight, 30, 20);

    const tc_ui_presentation_metrics platform_metrics{
        2.0f,
        1.25f,
        tc_ui_size{
            static_cast<float>(kWidth),
            static_cast<float>(kHeight),
        },
        tc_ui_insets{1.0f, 2.0f, 3.0f, 4.0f},
    };
    if (!document.document.set_presentation_metrics(platform_metrics)) {
        std::fprintf(stderr, "Failed to publish probe presentation metrics\n");
        return 1;
    }
    const std::uint64_t revision_before_resize = document.document.presentation_revision();
    const bool inplace_ok =
        render_and_check(*device, render_context, pass, scene, input, input, kResizedWidth, kResizedHeight, 30, 26);
    tc_ui_presentation_metrics resized_metrics{};
    const bool resized_metrics_ok =
        document.document.presentation_metrics(resized_metrics) &&
        resized_metrics.physical_extent.width == kResizedWidth &&
        resized_metrics.physical_extent.height == kResizedHeight &&
        resized_metrics.density_scale == platform_metrics.density_scale &&
        resized_metrics.font_scale == platform_metrics.font_scale &&
        resized_metrics.physical_safe_insets.left == 1.0f && resized_metrics.physical_safe_insets.top == 2.0f &&
        resized_metrics.physical_safe_insets.right == 3.0f && resized_metrics.physical_safe_insets.bottom == 4.0f &&
        document.document.presentation_revision() > revision_before_resize;

    pass.destroy();
    scene.destroy();
    device->destroy(output);
    device->destroy(input);

    if (!distinct_ok || !inplace_ok || !resized_metrics_ok) {
        std::fprintf(stderr,
                     "UIWidgetPass resize smoke failed: distinct=%d inplace=%d "
                     "metrics=%d\n",
                     distinct_ok,
                     inplace_ok,
                     resized_metrics_ok);
        return 1;
    }
    return check_font_roles(*device, render_context) ? 0 : 1;
}

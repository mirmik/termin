#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <vector>

#include <tc_profiler.h>

#include <termin/gui_native/command_model.hpp>
#include <termin/gui_native/dynamic_texture_lease.hpp>
#include <termin/gui_native/menu_bar.hpp>
#include <termin/gui_native/offscreen_composition.hpp>
#include <termin/gui_native/overlay_layout.hpp>
#include <termin/gui_native/render_prepared_widget.hpp>
#include <termin/gui_native/text_input.hpp>

#include <tgfx2/device_factory.hpp>
#include <tgfx2/graphics_host.hpp>

namespace {

    class PreparedPaintProbe final : public termin::gui_native::NativeWidget,
                                     public termin::gui_native::RenderPreparedWidget {
    public:
        PreparedPaintProbe(tc_ui_rect rect, tc_ui_srgb_color color)
            : rect_(rect), color_(color) {}

        void prepare_render(tgfx::RenderContext2&, tgfx::FontAtlas*, float) override {
            ++preparations;
            ready_to_paint_ = true;
        }

        void release_render_resources() override {
            ++releases;
            ready_to_paint_ = false;
        }

        void paint(tc_ui_document_handle, tc_ui_paint_context* context) override {
            if (!ready_to_paint_) {
                throw std::runtime_error("probe painted before preparation in the current frame");
            }
            ready_to_paint_ = false;
            tc_ui_painter_fill_rect(context, rect_, color_);
        }

        int preparations = 0;
        int releases = 0;

    private:
        tc_ui_rect rect_;
        tc_ui_srgb_color color_;
        bool ready_to_paint_ = false;
    };

    bool check_render_preparation_visibility(termin::gui_native::OffscreenGuiComposition& composition) {
        using termin::gui_native::OverlayLayout;

        const auto document = composition.document();
        auto* root = new OverlayLayout();
        auto* branch = new OverlayLayout();
        auto* nested = new PreparedPaintProbe({4, 4, 8, 8}, {1, 0, 0, 1});
        auto* sibling = new PreparedPaintProbe({20, 4, 8, 8}, {0, 1, 0, 1});
        document.adopt(root);
        const auto branch_handle = document.adopt(branch);
        const auto nested_handle = document.adopt(nested);
        const auto sibling_handle = document.adopt(sibling);
        if (!branch->add_child(nested_handle) || !root->add_child(branch_handle) ||
            !root->add_child(sibling_handle) || !document.add_root(*root)) {
            std::fprintf(stderr, "failed to attach render preparation probes\n");
            return false;
        }

        const auto [width, height] = composition.framebuffer_size();
        const auto check_frame = [&](bool visible, int preparations, int releases, int frame) {
            branch->set_visible(visible);
            if (!composition.render_frame() || nested->preparations != preparations || nested->releases != releases ||
                sibling->preparations != frame || sibling->releases != 0) {
                std::fprintf(stderr, "incorrect render preparation on frame %d: nested=(%d, %d), sibling=(%d, %d)\n",
                             frame, nested->preparations, nested->releases, sibling->preparations, sibling->releases);
                return false;
            }
            const auto pixels = composition.read_frame_rgba_float();
            if (pixels.size() != static_cast<size_t>(width) * height * 4u) {
                std::fprintf(stderr, "failed to read render preparation probe frame %d\n", frame);
                return false;
            }
            const float nested_red = pixels[(8u * width + 8u) * 4u];
            const float sibling_green = pixels[(8u * width + 24u) * 4u + 1u];
            if ((visible ? nested_red < 0.9f : nested_red > 0.1f) || sibling_green < 0.9f) {
                std::fprintf(stderr, "incorrect render preparation probe pixels on frame %d\n", frame);
                return false;
            }
            return true;
        };
        return check_frame(true, 1, 0, 1) && check_frame(false, 1, 1, 2) &&
               check_frame(false, 1, 1, 3) && check_frame(true, 2, 1, 4) &&
               document.remove_root(*root);
    }

    bool check_failed_submission(termin::gui_native::OffscreenGuiComposition& composition) {
        class BadClip final : public termin::gui_native::NativeWidget {
        public:
            void paint(tc_ui_document_handle, tc_ui_paint_context* painter) override {
                tc_ui_painter_pop_clip(painter);
            }
        };
        const auto document = composition.document();
        auto* bad = new BadClip();
        document.adopt(bad);
        if (!document.add_root(*bad)) {
            std::fprintf(stderr, "failed to attach the invalid clip probe\n");
            return false;
        }
        const auto generation = composition.frame_generation();
        const auto frames = composition.renderer().rendered_frame_count();
        if (composition.render_frame() || composition.frame_generation() != generation ||
            composition.renderer().rendered_frame_count() != frames || composition.latest_frame_texture() ||
            composition.latest_frame_size() != std::pair<int, int>{0, 0}) {
            std::fprintf(stderr, "rejected UI commands were published as a frame\n");
            return false;
        }
        if (!document.remove_root(*bad) || !composition.render_frame() ||
            composition.frame_generation() != generation + 1 ||
            composition.renderer().rendered_frame_count() != frames + 1 || !composition.latest_frame_texture()) {
            std::fprintf(stderr, "the renderer did not recover from rejected UI commands\n");
            return false;
        }
        return true;
    }

    int find_section(const tc_frame_profile& frame, const char* name, int parent_index) {
        for (int index = 0; index < frame.section_count; ++index) {
            const tc_section_timing& section = frame.sections[index];
            if (section.parent_index == parent_index && std::strcmp(section.name, name) == 0) {
                return index;
            }
        }
        return -1;
    }

    tgfx::BackendType offscreen_backend() {
        if (tgfx::backend_is_compiled(tgfx::BackendType::Vulkan)) {
            return tgfx::BackendType::Vulkan;
        }
        if (tgfx::backend_is_compiled(tgfx::BackendType::D3D11)) {
            return tgfx::BackendType::D3D11;
        }
        return tgfx::BackendType::Null;
    }

} // namespace

int main() {
    try {
        const tgfx::BackendType backend = offscreen_backend();
        if (backend == tgfx::BackendType::Null) {
            std::printf("offscreen composition test skipped: no Vulkan or D3D11 backend compiled\n");
            return 77;
        }

        termin::gui_native::OffscreenGuiCompositionConfig config;
        if (config.backend != termin::gui_native::default_offscreen_backend()) {
            std::fprintf(stderr, "offscreen config did not use canonical default backend\n");
            return 1;
        }
        config.width = 64;
        config.height = 48;
        config.backend = backend;
        config.continuous_rendering = false;
        config.renderer.font_path = TERMIN_GUI_NATIVE_TEST_FONT;
        config.shader_compiler_path = TERMIN_GUI_NATIVE_TEST_SHADERC;

        termin::gui_native::OffscreenGuiComposition composition(std::move(config));
        tc_ui_presentation_metrics metrics{};
        if (!composition.document().presentation_metrics(metrics) ||
            metrics.physical_extent.width != 64.0f || metrics.physical_extent.height != 48.0f ||
            metrics.density_scale != 1.0f || metrics.font_scale != 1.0f) {
            std::fprintf(stderr, "offscreen document did not publish presentation metrics before its first frame\n");
            return 1;
        }
        if (composition.renderer().frame_sink_encoding() != tgfx::TextureEncoding::Linear) {
            std::fprintf(stderr, "offscreen composition did not declare its linear frame sink\n");
            return 1;
        }
        if (composition.graphics().owns_application_domain()) {
            std::fprintf(stderr, "offscreen composition claimed application graphics\n");
            return 1;
        }
        tc_profiler_clear_history();
        tc_profiler_set_enabled(true);
        tc_profiler_begin_frame();
        tc_profiler_begin_section("UI Compose");
        const bool rendered = composition.render_frame();
        tc_profiler_end_section();
        tc_profiler_begin_section("After Render");
        tc_profiler_end_section();
        tc_profiler_end_frame();
        tc_profiler_set_enabled(false);
        if (!rendered || composition.frame_generation() != 1) {
            std::fprintf(stderr, "offscreen composition did not publish a frame\n");
            return 1;
        }
        if (composition.graphics().device().texture_desc(composition.latest_frame_texture()).format !=
            tgfx::PixelFormat::RGBA16F) {
            std::fprintf(stderr, "offscreen composition quantized DisplayLinear output\n");
            return 1;
        }
        const tc_frame_profile* profile = tc_profiler_history_at(0);
        const int compose = profile ? find_section(*profile, "UI Compose", -1) : -1;
        const char* stages[] = {
            "UI Presentation Sync",
            "UI Begin Frame",
            "UI Before Frame",
            "UI Texture Sync",
            "UI Document Paint",
            "UI Submit",
            "UI Present",
        };
        if (!profile || compose < 0 || find_section(*profile, "After Render", -1) < 0) {
            std::fprintf(stderr, "document renderer profiler stack was unbalanced\n");
            return 1;
        }
        for (const char* stage : stages) {
            if (find_section(*profile, stage, compose) < 0) {
                std::fprintf(stderr, "document renderer profiler stage is missing: %s\n", stage);
                return 1;
            }
        }
        tc_profiler_capture* cadence_capture = tc_profiler_capture_create(1);
        if (!cadence_capture) {
            std::fprintf(stderr, "failed to create cadence-only profiler capture\n");
            return 1;
        }
        tc_profiler_capture_set_active(cadence_capture, true);
        tc_profiler_begin_frame();
        const bool cadence_rendered = composition.render_frame();
        tc_profiler_end_frame();
        const tc_frame_profile* cadence_frame = tc_profiler_capture_at(cadence_capture, 0);
        if (!cadence_rendered || !cadence_frame || cadence_frame->sections_profiled ||
            cadence_frame->section_count != 0) {
            std::fprintf(stderr, "document renderer emitted sections during cadence-only capture\n");
            tc_profiler_capture_destroy(cadence_capture);
            return 1;
        }
        tc_profiler_capture_destroy(cadence_capture);
        const std::vector<float> first = composition.read_frame_rgba_float();
        if (first.size() != 64u * 48u * 4u || first[3] < 0.9f || std::fabs(first[0] - 0.03f) > 0.03f) {
            std::fprintf(stderr, "offscreen readback returned invalid pixels\n");
            return 1;
        }
        if (!check_render_preparation_visibility(composition) || !check_failed_submission(composition)) {
            return 1;
        }

        auto* input = new termin::gui_native::TextInput();
        composition.document().adopt(input);
        composition.document().add_root(*input);
        composition.document().set_focus(*input);
        composition.push_key(tc_ui_key_event{TC_UI_KEY_DOWN, TC_UI_KEY_A, 0, 0, false});
        composition.push_text("headless");
        if (composition.pump_input() != 2 || input->text() != "headless") {
            std::fprintf(stderr, "normalized input did not reach the tc_ui_document\n");
            return 1;
        }

        auto commands = std::make_shared<termin::gui_native::CommandModel>();
        const termin::gui_native::CommandId redo =
            commands->append(termin::gui_native::CommandData{"redo", "Redo", {}, "Ctrl+Y"});
        commands->append(termin::gui_native::CommandData{"copy-global", "Copy", {}, "Ctrl+C"});
        auto* menu_bar = new termin::gui_native::MenuBar();
        composition.document().adopt(menu_bar);
        composition.document().add_root(*menu_bar);
        menu_bar->set_entries({{"edit", "Edit", commands}});
        std::vector<std::string> activated;
        menu_bar->activated().connect(
            [&activated](termin::gui_native::MenuBar&,
                         size_t,
                         termin::gui_native::CommandId,
                         const termin::gui_native::CommandData& command) { activated.push_back(command.stable_id); });
        composition.renderer().set_unhandled_key_handler([menu_bar](const tc_ui_key_event& event) {
            return menu_bar->dispatch_shortcut(event.key, event.modifiers);
        });
        composition.push_key(tc_ui_key_event{TC_UI_KEY_DOWN, TC_UI_KEY_Y, 0, TC_UI_MOD_CTRL, false});
        if (composition.pump_input() != 1 || activated != std::vector<std::string>{"redo"}) {
            std::fprintf(stderr, "offscreen composition did not route an unhandled global shortcut\n");
            return 1;
        }
        commands->set_enabled(redo, false);
        composition.push_key(tc_ui_key_event{TC_UI_KEY_DOWN, TC_UI_KEY_Y, 0, TC_UI_MOD_CTRL, false});
        composition.push_key(tc_ui_key_event{TC_UI_KEY_DOWN, TC_UI_KEY_C, 0, TC_UI_MOD_CTRL, false});
        if (composition.pump_input() != 2 || activated != std::vector<std::string>{"redo"}) {
            std::fprintf(stderr, "offscreen composition bypassed disabled or focused-widget shortcuts\n");
            return 1;
        }

        termin::gui_native::DynamicTextureLease lease(composition.renderer());
        std::vector<uint8_t> pixels(3u * 2u * 4u, 127);
        lease.set_rgba8(3, 2, pixels, tgfx::TextureEncoding::SRGB);
        if (lease.empty()) {
            std::fprintf(stderr, "renderer-bound texture lease was not created\n");
            return 1;
        }

        composition.resize(32, 24);
        if (!composition.document().presentation_metrics(metrics) ||
            metrics.physical_extent.width != 32.0f || metrics.physical_extent.height != 24.0f) {
            std::fprintf(stderr, "resize did not update offscreen presentation metrics before the next frame\n");
            return 1;
        }
        if (composition.latest_frame_size() != std::pair<int, int>{64, 48} ||
            composition.read_frame_rgba_float().size() != 64u * 48u * 4u) {
            std::fprintf(stderr, "resize invalidated the last published frame too early\n");
            return 1;
        }
        if (!composition.render_frame() || composition.framebuffer_size() != std::pair<int, int>{32, 24} ||
            composition.read_frame_rgba_float().size() != 32u * 24u * 4u) {
            std::fprintf(stderr, "resized offscreen frame was not published\n");
            return 1;
        }

        int work_wakes = 0;
        composition.set_repaint_wakeup([&] { ++work_wakes; });
        const int before_input_wakes = work_wakes;
        composition.push_text(" wake");
        if (work_wakes <= before_input_wakes || !composition.has_pending_input()) {
            std::fprintf(stderr, "offscreen input did not wake the waiting host\n");
            return 1;
        }
        composition.pump_input();
        if (composition.has_pending_input()) {
            std::fprintf(stderr, "offscreen input remained pending after drain\n");
            return 1;
        }
        const int before_close_wakes = work_wakes;
        composition.request_close();
        if (work_wakes <= before_close_wakes) {
            std::fprintf(stderr, "offscreen close did not wake the host\n");
            return 1;
        }
        composition.set_repaint_wakeup({});
        if (!composition.should_close()) {
            std::fprintf(stderr, "composition close request was not observable\n");
            return 1;
        }
        composition.document().clear_focus(*input);
        composition.close();
        if (composition.is_open() || !lease.released()) {
            std::fprintf(stderr, "offscreen shutdown order was violated\n");
            return 1;
        }
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "offscreen composition test failed: %s\n", error.what());
        return 1;
    }
}

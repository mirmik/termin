#include <termin/gui_native/document_renderer.hpp>

#include "document_renderer_internal.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

#include <tc_profiler.h>
#include <tcbase/tc_log.h>

#include <termin/gui_native/color_picker.hpp>
#include <termin/gui_native/native_document_painter.hpp>

#include <tgfx2/descriptors.hpp>
#include <tgfx2/graphics_host.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>

namespace termin::gui_native {

    namespace {

        class ProfilerSection final {
        public:
            explicit ProfilerSection(const char* name)
                : active_(tc_profiler_enabled()) {
                if (active_)
                    tc_profiler_begin_section(name);
            }

            ~ProfilerSection() {
                if (active_)
                    tc_profiler_end_section();
            }

            ProfilerSection(const ProfilerSection&) = delete;
            ProfilerSection& operator=(const ProfilerSection&) = delete;

        private:
            bool active_;
        };

        [[noreturn]] void renderer_error(const std::string& message) {
            tc_log_error("[gui-native-document-renderer] %s", message.c_str());
            throw std::logic_error(message);
        }

        tgfx::TextureHandle create_color_target(tgfx::IRenderDevice& device, int width, int height, int samples) {
            tgfx::TextureDesc description;
            description.width = static_cast<uint32_t>(width);
            description.height = static_cast<uint32_t>(height);
            // The painter publishes DisplayLinear. Quantizing that content to
            // linear UNORM8 creates severe banding in dark gradients before the
            // physical sink can apply its sRGB output transform.
            description.format = tgfx::PixelFormat::RGBA16F;
            description.sample_count = static_cast<uint32_t>(samples);
            description.usage = tgfx::TextureUsage::ColorAttachment;
            if (samples == 1)
                description.usage = description.usage | tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopySrc;
            auto texture = device.create_texture(description);
            if (!texture || device.texture_desc(texture).sample_count != description.sample_count) {
                if (texture)
                    device.destroy(texture);
                renderer_error("DocumentRenderer failed to allocate RGBA16F color target with " +
                               std::to_string(samples) + " sample(s)");
            }
            return texture;
        }

    } // namespace

    struct DocumentRenderer::Impl {
        DocumentRenderer* facade;
        tgfx::GraphicsHost* graphics;
        TcDocument document;
        DocumentRendererConfig config;
        DocumentFrameSink* frame_sink;
        DocumentPlatformServices* platform;
        tgfx::IRenderDevice* device;
        tgfx::RenderContext2* context;
        NativeDocumentPainter painter;
        tgfx::TextureHandle color_target{};
        tgfx::TextureHandle msaa_target{};
        int msaa_samples = 4;
        int target_samples = 1;
        float font_scale = 1.0f;
        int target_width = 0;
        int target_height = 0;
        size_t rendered_frames = 0;
        std::atomic<bool> repaint_requested{true};
        std::mutex repaint_wakeup_mutex;
        std::function<void()> repaint_wakeup;
        UnhandledKeyHandler unhandled_key_handler;
        std::function<void(tgfx::RenderContext2&)> before_frame;
        std::vector<tc_widget_handle> color_pickers;
        std::shared_ptr<DocumentRendererLeaseState> texture_leases;
        std::string clipboard_buffer;
        std::atomic<bool> closed{false};

        Impl(DocumentRenderer& renderer_facade,
             tgfx::GraphicsHost& graphics_ref,
             TcDocument document_ref,
             DocumentRendererConfig renderer_config,
             DocumentFrameSink& sink,
             DocumentPlatformServices& services)
            : facade(&renderer_facade),
              graphics(&graphics_ref),
              document(document_ref),
              config(std::move(renderer_config)),
              frame_sink(&sink),
              platform(&services),
              device(&graphics_ref.device()),
              context(&graphics_ref.context()) {
            if (!document.valid()) {
                renderer_error("DocumentRenderer requires a live TcDocument");
            }
            if (config.font_path.empty()) {
                renderer_error("DocumentRenderer requires a resolved font path");
            }
            if (!painter.set_default_font_path(config.font_path, config.font_size)) {
                renderer_error("DocumentRenderer failed to load UI font: " + config.font_path);
            }
            painter.bind_text_measurer(document);

            try {
                if (!platform->set_text_input_enabled(config.enable_text_input)) {
                    renderer_error("DocumentRenderer platform rejected text-input configuration");
                }
                document.set_clipboard(&clipboard_get, &clipboard_set, this);
                document.set_cursor_changed_callback(&cursor_changed, this);
                texture_leases = std::make_shared<DocumentRendererLeaseState>();
                texture_leases->request_repaint = [this]() {
                    facade->request_repaint();
                };
                texture_leases->graphics = graphics;
                texture_leases->document = document;
            } catch (...) {
                document.set_cursor_changed_callback(nullptr, nullptr);
                document.set_clipboard(nullptr, nullptr, nullptr);
                document.set_text_measurer(nullptr, nullptr);
                try {
                    platform->set_text_input_enabled(false);
                } catch (...) {
                    tc_log_error("[gui-native-document-renderer] failed to roll back text input");
                }
                throw;
            }
        }

        static const char* clipboard_get(void* user_data) {
            auto& self = *static_cast<Impl*>(user_data);
            try {
                self.clipboard_buffer = self.platform->clipboard_text();
                return self.clipboard_buffer.c_str();
            } catch (const std::exception& error) {
                tc_log_error("[gui-native-document-renderer] clipboard read failed: %s", error.what());
            } catch (...) {
                tc_log_error("[gui-native-document-renderer] clipboard read failed with unknown exception");
            }
            return nullptr;
        }

        static bool clipboard_set(void* user_data, const char* text, size_t byte_length) {
            auto& self = *static_cast<Impl*>(user_data);
            try {
                return self.platform->set_clipboard_text(std::string(text ? text : "", byte_length));
            } catch (const std::exception& error) {
                tc_log_error("[gui-native-document-renderer] clipboard write failed: %s", error.what());
            } catch (...) {
                tc_log_error("[gui-native-document-renderer] clipboard write failed with unknown exception");
            }
            return false;
        }

        static void cursor_changed(void* user_data, tc_ui_cursor_intent cursor) {
            auto& self = *static_cast<Impl*>(user_data);
            try {
                if (!self.platform->set_cursor(cursor)) {
                    tc_log_error("[gui-native-document-renderer] platform rejected cursor update");
                    return;
                }
                self.facade->request_repaint();
            } catch (const std::exception& error) {
                tc_log_error("[gui-native-document-renderer] cursor update failed: %s", error.what());
            } catch (...) {
                tc_log_error("[gui-native-document-renderer] cursor update failed with unknown exception");
            }
        }

        void require_open(const char* operation) const {
            if (closed || !graphics || graphics->is_closed() || !document.valid() || !frame_sink || !platform) {
                renderer_error(std::string("DocumentRenderer::") + operation + " called after dependency shutdown");
            }
        }

        void release_targets(bool release_output) {
            if (msaa_target) {
                device->destroy(msaa_target);
                msaa_target = {};
                target_samples = 1;
            }
            if (release_output && color_target) {
                device->destroy(color_target);
                color_target = {};
            }
            device->invalidate_render_target_cache();
        }

        void ensure_target(int width, int height) {
            const bool resized = target_width != width || target_height != height;
            if ((resized && color_target) || (msaa_target && target_samples != msaa_samples)) {
                device->wait_idle();
                release_targets(resized);
            }
            if (!color_target) {
                color_target = create_color_target(*device, width, height, 1);
                target_width = width;
                target_height = height;
            }
            if (msaa_samples > 1 && !msaa_target) {
                msaa_target = create_color_target(*device, width, height, msaa_samples);
                target_samples = msaa_samples;
            }
        }

        void close() {
            if (closed)
                return;
            if (!document.valid()) {
                renderer_error("TcDocument must outlive DocumentRenderer");
            }
            if (!graphics || graphics->is_closed()) {
                renderer_error("GraphicsHost must outlive DocumentRenderer");
            }
            unhandled_key_handler = {};
            {
                std::lock_guard lock(repaint_wakeup_mutex);
                repaint_wakeup = {};
            }
            before_frame = {};
            color_pickers.clear();
            try {
                if (!platform->set_text_input_enabled(false)) {
                    tc_log_error("[gui-native-document-renderer] platform rejected text-input shutdown");
                }
            } catch (const std::exception& error) {
                tc_log_error("[gui-native-document-renderer] text-input shutdown failed: %s", error.what());
            } catch (...) {
                tc_log_error("[gui-native-document-renderer] text-input shutdown failed with unknown exception");
            }
            document.set_cursor_changed_callback(nullptr, nullptr);
            document.set_clipboard(nullptr, nullptr, nullptr);
            texture_leases->close_all();
            device->wait_idle();
            painter.close();
            if (color_target)
                release_targets(true);
            document = TcDocument{};
            frame_sink = nullptr;
            platform = nullptr;
            context = nullptr;
            device = nullptr;
            graphics = nullptr;
            closed = true;
        }
    };

    DocumentRenderer::DocumentRenderer(tgfx::GraphicsHost& graphics,
                                       TcDocument document,
                                       DocumentRendererConfig config,
                                       DocumentFrameSink& frame_sink,
                                       DocumentPlatformServices& platform_services)
        : impl_(std::make_unique<Impl>(*this, graphics, document, std::move(config), frame_sink, platform_services)) {}

    DocumentRenderer::~DocumentRenderer() {
        if (!impl_ || impl_->closed)
            return;
        try {
            impl_->close();
        } catch (const std::exception& error) {
            tc_log_error("[gui-native-document-renderer] destructor shutdown failed: %s", error.what());
        } catch (...) {
            tc_log_error("[gui-native-document-renderer] destructor shutdown failed with unknown exception");
        }
    }

    tgfx::GraphicsHost& DocumentRenderer::graphics() {
        impl_->require_open("graphics");
        return *impl_->graphics;
    }

    const tgfx::GraphicsHost& DocumentRenderer::graphics() const {
        impl_->require_open("graphics");
        return *impl_->graphics;
    }

    tgfx::IRenderDevice& DocumentRenderer::device() {
        return graphics().device();
    }

    const tgfx::IRenderDevice& DocumentRenderer::device() const {
        return graphics().device();
    }

    TcDocument DocumentRenderer::document() const {
        impl_->require_open("document");
        return impl_->document;
    }

    tc_ui_event_result DocumentRenderer::dispatch_pointer(const tc_ui_pointer_event& event) {
        impl_->require_open("dispatch_pointer");
        const tc_ui_event_result result = impl_->document.dispatch_pointer_event(event);
        request_repaint();
        return result;
    }

    tc_ui_event_result DocumentRenderer::dispatch_key(const tc_ui_key_event& event) {
        impl_->require_open("dispatch_key");
        tc_ui_event_result result = impl_->document.dispatch_key_event(event);
        if (result == TC_UI_EVENT_IGNORED && event.type == TC_UI_KEY_DOWN && !event.repeat &&
            impl_->unhandled_key_handler) {
            try {
                if (impl_->unhandled_key_handler(event)) {
                    result = TC_UI_EVENT_HANDLED;
                }
            } catch (const std::exception& error) {
                tc_log_error("[gui-native-document-renderer] unhandled-key callback failed: %s", error.what());
                throw;
            } catch (...) {
                tc_log_error("[gui-native-document-renderer] unhandled-key callback failed with "
                             "an unknown exception");
                throw;
            }
        }
        request_repaint();
        return result;
    }

    tc_ui_event_result DocumentRenderer::dispatch_text(const std::string& utf8) {
        impl_->require_open("dispatch_text");
        const tc_ui_text_event event{utf8.c_str()};
        const tc_ui_event_result result = impl_->document.dispatch_text_event(event);
        request_repaint();
        return result;
    }

    std::pair<int, int> DocumentRenderer::framebuffer_size() const {
        impl_->require_open("framebuffer_size");
        return impl_->frame_sink->framebuffer_size();
    }

    void DocumentRenderer::set_msaa_samples(int samples) {
        impl_->require_open("set_msaa_samples");
        if (samples < 1 || samples > 16 || (samples & (samples - 1)) != 0)
            renderer_error("DocumentRenderer MSAA sample count must be 1, 2, 4, 8 or 16");
        if (impl_->msaa_samples == samples)
            return;
        impl_->msaa_samples = samples;
        request_repaint();
    }

    void DocumentRenderer::set_clear_linear_color(termin::LinearColor color) {
        impl_->require_open("set_clear_linear_color");
        if (!std::isfinite(color.r) || !std::isfinite(color.g) || !std::isfinite(color.b) ||
            !std::isfinite(color.a) || color.a < 0 || color.a > 1)
            renderer_error("DocumentRenderer requires a finite clear color with alpha in [0, 1]");
        impl_->config.clear_linear_color = color;
        request_repaint();
    }

    void DocumentRenderer::set_font_scale(float scale) {
        impl_->require_open("set_font_scale");
        if (impl_->font_scale == scale)
            return;
        const float effective = scale * impl_->frame_sink->content_scale();
        if (!std::isfinite(scale) || scale <= 0 || !std::isfinite(effective) || effective <= 0)
            renderer_error("DocumentRenderer font scale must be finite and positive");
        impl_->font_scale = scale;
        request_repaint();
    }

    bool DocumentRenderer::sync_presentation_metrics() {
        impl_->require_open("sync_presentation_metrics");
        const auto [width, height] = framebuffer_size();
        if (width <= 0 || height <= 0) {
            return false;
        }
        const float density_scale = impl_->frame_sink->content_scale();
        const tc_ui_presentation_metrics metrics{
            density_scale,
            impl_->font_scale,
            tc_ui_size{
                static_cast<float>(width),
                static_cast<float>(height),
            },
            tc_ui_insets{},
        };
        if (!std::isfinite(density_scale) || density_scale <= 0.0f ||
            !impl_->document.set_presentation_metrics(metrics)) {
            renderer_error("DocumentRenderer received invalid per-window presentation metrics");
        }
        return true;
    }

    bool DocumentRenderer::render_frame() {
        impl_->require_open("render_frame");
        int width = 0;
        int height = 0;
        {
            ProfilerSection profile("UI Presentation Sync");
            std::tie(width, height) = framebuffer_size();
            if (width <= 0 || height <= 0)
                return false;
            if (!sync_presentation_metrics())
                return false;
            impl_->repaint_requested.store(false, std::memory_order_release);
            impl_->ensure_target(width, height);
        }

        {
            ProfilerSection profile("UI Begin Frame");
            impl_->context->begin_frame();
        }
        {
            ProfilerSection profile("UI Before Frame");
            if (impl_->before_frame) {
                try {
                    impl_->before_frame(*impl_->context);
                } catch (const std::exception& error) {
                    tc_log_error("[gui-native-document-renderer] before-frame callback failed: %s", error.what());
                    throw;
                } catch (...) {
                    tc_log_error("[gui-native-document-renderer] before-frame callback failed with "
                                 "an unknown exception");
                    throw;
                }
            }
        }
        {
            ProfilerSection profile("UI Texture Sync");
            for (auto iterator = impl_->color_pickers.begin(); iterator != impl_->color_pickers.end();) {
                tc_widget* widget = tc_ui_document_resolve_widget(impl_->document.handle(), *iterator);
                auto* picker = widget ? dynamic_cast<ColorPicker*>(static_cast<Widget*>(widget->body)) : nullptr;
                if (!picker) {
                    tc_log_error("[gui-native-document-renderer] registered ColorPicker was "
                                 "destroyed without renderer unregistration");
                    iterator = impl_->color_pickers.erase(iterator);
                    continue;
                }
                impl_->painter.sync_color_picker_surfaces(*impl_->context, *picker);
                ++iterator;
            }
        }
        {
            ProfilerSection profile("UI Render Widget Preparation");
            tc_ui_presentation_metrics presentation_metrics{};
            if (!impl_->document.presentation_metrics(presentation_metrics)) {
                renderer_error("DocumentRenderer failed to read presentation metrics for render widgets");
            }
            const UiDocumentSubmission submission{
                impl_->document,
                0,
                0,
                presentation_metrics,
            };
            impl_->painter.prepare_documents(
                *impl_->context, width, height, std::span<const UiDocumentSubmission>(&submission, 1));
        }
        std::size_t painted = 0;
        {
            ProfilerSection profile("UI Document Paint");
            tgfx::ColorAttachmentDesc color;
            color.texture = impl_->msaa_target ? impl_->msaa_target : impl_->color_target;
            if (impl_->msaa_target)
                color.resolve_texture = impl_->color_target;
            color.clear_color = impl_->config.clear_linear_color;
            tgfx::RenderPassDesc pass;
            pass.colors.push_back(color);
            if (!impl_->context->begin_pass(pass)) {
                impl_->context->end_frame();
                renderer_error("DocumentRenderer failed to begin UI render pass");
            }
            tc_ui_presentation_metrics presentation_metrics{};
            if (!impl_->document.presentation_metrics(presentation_metrics)) {
                renderer_error("DocumentRenderer failed to read synchronized presentation metrics");
            }
            const UiDocumentSubmission submission{
                impl_->document,
                0,
                0,
                presentation_metrics,
            };
            painted = impl_->painter.paint_documents(
                *impl_->context, width, height, std::span<const UiDocumentSubmission>(&submission, 1));
            impl_->context->end_pass();
        }
        {
            ProfilerSection profile("UI Submit");
            impl_->context->end_frame();
        }
        // Always close the pass and frame, including after a rejected batch.
        if (painted != 1) {
            tc_log_error("[gui-native-document-renderer] document paint failed, skipping presentation");
            return false;
        }
        {
            ProfilerSection profile("UI Present");
            impl_->frame_sink->publish_display_linear_frame(impl_->color_target);
        }
        ++impl_->rendered_frames;
        return true;
    }

    void DocumentRenderer::set_unhandled_key_handler(UnhandledKeyHandler handler) {
        impl_->require_open("set_unhandled_key_handler");
        impl_->unhandled_key_handler = std::move(handler);
    }

    void DocumentRenderer::set_before_frame_callback(std::function<void(tgfx::RenderContext2&)> callback) {
        impl_->require_open("set_before_frame_callback");
        impl_->before_frame = std::move(callback);
        request_repaint();
    }

    void DocumentRenderer::register_color_picker(ColorPicker& picker) {
        impl_->require_open("register_color_picker");
        if (!tc_ui_document_handle_eq(picker.document(), impl_->document.handle())) {
            renderer_error("DocumentRenderer cannot register a ColorPicker from another tc_ui_document");
        }
        const tc_widget_handle handle = picker.handle();
        if (std::none_of(impl_->color_pickers.begin(),
                         impl_->color_pickers.end(),
                         [handle](tc_widget_handle candidate) { return tc_widget_handle_eq(candidate, handle); })) {
            impl_->color_pickers.push_back(handle);
            request_repaint();
        }
    }

    void DocumentRenderer::unregister_color_picker(ColorPicker& picker) {
        impl_->require_open("unregister_color_picker");
        impl_->painter.release_color_picker_surfaces(picker);
        const tc_widget_handle handle = picker.handle();
        impl_->color_pickers.erase(
            std::remove_if(impl_->color_pickers.begin(),
                           impl_->color_pickers.end(),
                           [handle](tc_widget_handle candidate) { return tc_widget_handle_eq(candidate, handle); }),
            impl_->color_pickers.end());
        request_repaint();
    }

    void DocumentRenderer::request_repaint() {
        if (impl_ && !impl_->closed) {
            if (!impl_->repaint_requested.exchange(true, std::memory_order_acq_rel)) {
                std::function<void()> wake;
                {
                    std::lock_guard lock(impl_->repaint_wakeup_mutex);
                    wake = impl_->repaint_wakeup;
                }
                if (wake)
                    wake();
            }
        }
    }

    void DocumentRenderer::set_repaint_wakeup(std::function<void()> callback) {
        impl_->require_open("set_repaint_wakeup");
        const auto wake = callback;
        {
            std::lock_guard lock(impl_->repaint_wakeup_mutex);
            impl_->repaint_wakeup = std::move(callback);
        }
        if (wake && repaint_requested())
            wake();
    }

    bool DocumentRenderer::repaint_requested() const {
        return impl_ && impl_->repaint_requested.load(std::memory_order_acquire);
    }

    size_t DocumentRenderer::rendered_frame_count() const {
        impl_->require_open("rendered_frame_count");
        return impl_->rendered_frames;
    }

    tgfx::TextureHandle DocumentRenderer::color_target() const {
        impl_->require_open("color_target");
        return impl_->color_target;
    }

    tgfx::TextureEncoding DocumentRenderer::frame_sink_encoding() const {
        impl_->require_open("frame_sink_encoding");
        return impl_->frame_sink->destination_encoding();
    }

    void DocumentRenderer::wait_idle() {
        impl_->require_open("wait_idle");
        impl_->device->wait_idle();
    }

    void DocumentRenderer::close() {
        if (impl_)
            impl_->close();
    }

    bool DocumentRenderer::is_open() const {
        return impl_ && !impl_->closed;
    }

    std::shared_ptr<DocumentRendererLeaseState> DocumentRenderer::texture_lease_state() const {
        impl_->require_open("texture_lease_state");
        return impl_->texture_leases;
    }

} // namespace termin::gui_native

#pragma once

#include <termin/gui_native/tc_document.hpp>
#include <termin/gui_native/widgets.hpp>

#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <tuple>
#include <vector>

using namespace termin::gui_native;

namespace termin_gui_native_test {

    struct WidgetFixture {
        TcDocument document{tc_ui_document_create()};
        DocumentBuilder ui{document};

        WidgetFixture() = default;
        WidgetFixture(const WidgetFixture&) = delete;
        WidgetFixture& operator=(const WidgetFixture&) = delete;
        ~WidgetFixture() {
            tc_ui_document_destroy(document.get());
        }
    };

    struct PaintedRoots {
        tc_ui_draw_list* draw_list = tc_ui_draw_list_create();
        tc_ui_paint_context* context = tc_ui_paint_context_create(draw_list);

        explicit PaintedRoots(TcDocument document) {
            document.paint_roots(context);
        }
        PaintedRoots(const PaintedRoots&) = delete;
        PaintedRoots& operator=(const PaintedRoots&) = delete;
        ~PaintedRoots() {
            tc_ui_paint_context_destroy(context);
            tc_ui_draw_list_destroy(draw_list);
        }
    };

    inline tc_ui_event_result key_down(TcDocument document, int32_t key, int32_t modifiers = 0) {
        tc_ui_key_event event{};
        event.type = TC_UI_KEY_DOWN;
        event.key = key;
        event.modifiers = modifiers;
        return document.dispatch_key_event(event);
    }

    inline tc_ui_event_result pointer_event(TcDocument document,
                                            tc_ui_pointer_event_type type,
                                            float x,
                                            float y,
                                            int32_t button = 0,
                                            int32_t modifiers = 0,
                                            uint32_t click_count = 0) {
        tc_ui_pointer_event event{};
        event.type = type;
        event.x = x;
        event.y = y;
        event.button = button;
        event.modifiers = modifiers;
        event.click_count = click_count;
        return document.dispatch_pointer_event(event);
    }

    inline bool near(float a, float b, float epsilon = 0.001f) {
        return std::fabs(a - b) <= epsilon;
    }

    inline std::vector<const tc_ui_draw_command*> commands_of_type(const tc_ui_draw_list* draw_list,
                                                                   tc_ui_draw_command_type type) {
        std::vector<const tc_ui_draw_command*> result;
        for (size_t index = 0; index < tc_ui_draw_list_command_count(draw_list); ++index) {
            const tc_ui_draw_command* command = tc_ui_draw_list_command_at(draw_list, index);
            if (command && command->type == type)
                result.push_back(command);
        }
        return result;
    }

    inline size_t count_commands(const tc_ui_draw_list* draw_list, tc_ui_draw_command_type type) {
        return commands_of_type(draw_list, type).size();
    }

    inline bool
    test_text_measure(void*, const char* text, size_t byte_length, float font_size, tc_ui_text_metrics* out_metrics) {
        if (!text || !out_metrics || font_size <= 0.0f) {
            return false;
        }
        float width = 0.0f;
        size_t offset = 0;
        while (offset < byte_length) {
            const uint8_t first = static_cast<uint8_t>(text[offset]);
            if (first < 0x80u) {
                if (first == static_cast<uint8_t>('i')) {
                    width += font_size * 0.25f;
                } else if (first == static_cast<uint8_t>('W')) {
                    width += font_size * 0.90f;
                } else {
                    width += font_size * 0.50f;
                }
                offset += 1;
            } else if ((first & 0xe0u) == 0xc0u && offset + 2 <= byte_length) {
                width += font_size * 0.60f;
                offset += 2;
            } else if ((first & 0xf0u) == 0xe0u && offset + 3 <= byte_length) {
                width += font_size * 0.70f;
                offset += 3;
            } else if ((first & 0xf8u) == 0xf0u && offset + 4 <= byte_length) {
                width += font_size;
                offset += 4;
            } else {
                return false;
            }
        }
        out_metrics->width = width;
        out_metrics->height = font_size;
        out_metrics->ascent = font_size * 0.8f;
        out_metrics->descent = font_size * 0.2f;
        out_metrics->line_height = font_size * 1.2f;
        return true;
    }

    inline void install_test_text_measurer(TcDocument document) {
        const auto metrics = tc_ui_presentation_metrics_identity(tc_ui_size{1920.0f, 1080.0f});
        assert(document.set_presentation_metrics(metrics));
        document.set_text_measurer(&test_text_measure, nullptr);
    }

    struct TestClipboard {
        std::string text;
    };

    inline const char* test_clipboard_get(void* user_data) {
        return static_cast<TestClipboard*>(user_data)->text.c_str();
    }

    inline bool test_clipboard_set(void* user_data, const char* text, size_t byte_length) {
        if (!user_data || (!text && byte_length > 0)) {
            return false;
        }
        static_cast<TestClipboard*>(user_data)->text.assign(text ? text : "", byte_length);
        return true;
    }

    inline void install_test_clipboard(TcDocument document, TestClipboard& clipboard) {
        document.set_clipboard(&test_clipboard_get, &test_clipboard_set, &clipboard);
    }

    class CapturingProbe final : public NativeWidget {
    public:
        CapturingProbe()
            : NativeWidget("CapturingProbe") {
            set_preferred_size(tc_ui_size{80.0f, 32.0f});
        }

        int down_count = 0;
        int move_count = 0;
        int up_count = 0;
        int cancel_count = 0;
        tc_ui_pointer_cancel_reason last_cancel_reason = TC_UI_POINTER_CANCEL_EXPLICIT;

        tc_ui_event_result pointer_event(tc_ui_document_handle document, const tc_ui_pointer_event* event) override {
            if (!event) {
                return TC_UI_EVENT_IGNORED;
            }
            if (event->type == TC_UI_POINTER_CANCEL) {
                cancel_count += 1;
                last_cancel_reason = event->cancel_reason;
                return TC_UI_EVENT_HANDLED;
            }
            const bool inside = event->x >= bounds().x && event->y >= bounds().y &&
                                event->x <= bounds().x + bounds().width && event->y <= bounds().y + bounds().height;
            const bool captured = tc_widget_handle_eq(tc_ui_document_pointer_capture(document), handle());
            if (event->type == TC_UI_POINTER_DOWN && inside) {
                down_count += 1;
                tc_ui_document_set_pointer_capture(document, handle());
                return TC_UI_EVENT_HANDLED;
            }
            if (event->type == TC_UI_POINTER_MOVE && captured) {
                move_count += 1;
                return TC_UI_EVENT_HANDLED;
            }
            if (event->type == TC_UI_POINTER_UP && captured) {
                up_count += 1;
                tc_ui_document_release_pointer_capture(document, handle());
                return TC_UI_EVENT_HANDLED;
            }
            return TC_UI_EVENT_IGNORED;
        }
    };

    class FocusProbe final : public NativeWidget {
    public:
        FocusProbe()
            : NativeWidget("FocusProbe") {
            set_focusable(true);
            set_preferred_size(tc_ui_size{80.0f, 32.0f});
        }

        int key_count = 0;
        int text_count = 0;
        int last_key = 0;

        tc_ui_event_result key_event(tc_ui_document_handle, const tc_ui_key_event* event) override {
            if (!event) {
                return TC_UI_EVENT_IGNORED;
            }
            key_count += 1;
            last_key = event->key;
            return TC_UI_EVENT_HANDLED;
        }

        tc_ui_event_result text_event(tc_ui_document_handle, const tc_ui_text_event* event) override {
            if (!event || !event->text) {
                return TC_UI_EVENT_IGNORED;
            }
            text_count += 1;
            return TC_UI_EVENT_HANDLED;
        }
    };

} // namespace termin_gui_native_test

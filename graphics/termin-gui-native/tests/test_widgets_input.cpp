#include "widgets_test_support.hpp"

namespace termin_gui_native_test {

    void test_standard_control_input_conformance() {
        int button_clicks = 0;
        int icon_clicks = 0;
        auto [document, ui] = WidgetFixture{};
        auto& root = ui.make_root<HStack>("controls");
        auto& button = ui.make<Button>("Run");
        auto& checkbox = ui.make<Checkbox>(false);
        auto& slider = ui.make<Slider>(0.5f);
        auto& icon = ui.make<IconButton>("I");
        root.add_preferred_child(button);
        root.add_preferred_child(checkbox);
        root.add_stretch_child(slider);
        root.add_preferred_child(icon);
        document.layout_roots(tc_ui_rect{0.0f, 0.0f, 360.0f, 40.0f});

        assert(button.focusable());
        assert(checkbox.focusable());
        assert(slider.focusable());
        assert(icon.focusable());

        button.clicked().connect([&](Button&) { ++button_clicks; });
        icon.clicked().connect([&](IconButton&) { ++icon_clicks; });

        auto repeat_key = [&](int32_t code) {
            tc_ui_key_event event{};
            event.type = TC_UI_KEY_DOWN;
            event.key = code;
            event.repeat = true;
            return document.dispatch_key_event(event);
        };
        tc_ui_key_event release_space{};
        release_space.type = TC_UI_KEY_UP;
        release_space.key = TC_UI_KEY_SPACE;

        assert(document.set_focus(button));
        assert(key_down(document, TC_UI_KEY_ENTER) == TC_UI_EVENT_HANDLED);
        assert(button_clicks == 1);
        assert(repeat_key(TC_UI_KEY_ENTER) == TC_UI_EVENT_HANDLED);
        assert(button_clicks == 1);

        assert(key_down(document, TC_UI_KEY_SPACE) == TC_UI_EVENT_HANDLED);
        assert(button.pressed());
        assert(repeat_key(TC_UI_KEY_SPACE) == TC_UI_EVENT_HANDLED);
        assert(button_clicks == 1);
        assert(document.dispatch_key_event(release_space) == TC_UI_EVENT_HANDLED);
        assert(!button.pressed());
        assert(button_clicks == 2);

        assert(document.set_focus(checkbox));
        assert(key_down(document, TC_UI_KEY_SPACE) == TC_UI_EVENT_HANDLED);
        assert(!checkbox.checked());
        assert(document.dispatch_key_event(release_space) == TC_UI_EVENT_HANDLED);
        assert(checkbox.checked());

        assert(document.set_focus(slider));
        assert(key_down(document, TC_UI_KEY_HOME) == TC_UI_EVENT_HANDLED);
        assert(near(slider.value(), slider.min_value()));
        assert(key_down(document, TC_UI_KEY_PAGE_UP) == TC_UI_EVENT_HANDLED);
        assert(slider.value() > slider.min_value());
        assert(key_down(document, TC_UI_KEY_END) == TC_UI_EVENT_HANDLED);
        assert(near(slider.value(), slider.max_value()));

        assert(document.set_focus(icon));
        assert(key_down(document, TC_UI_KEY_ENTER) == TC_UI_EVENT_HANDLED);
        assert(icon_clicks == 1);

        const float x = button.bounds().x + 4.0f;
        const float y = button.bounds().y + 4.0f;
        const auto right = tcbase::mouse_button_value(tcbase::MouseButton::RIGHT);
        assert(pointer_event(document, TC_UI_POINTER_DOWN, x, y, right) == TC_UI_EVENT_IGNORED);
        assert(pointer_event(document, TC_UI_POINTER_UP, x, y, right) == TC_UI_EVENT_IGNORED);
        assert(button_clicks == 2);
        assert(tc_widget_handle_is_invalid(document.pointer_capture()));

        tc_widget_set_enabled(button.c_widget(), false);
        assert(pointer_event(document, TC_UI_POINTER_DOWN, x, y) == TC_UI_EVENT_IGNORED);
        tc_widget_set_enabled(button.c_widget(), true);
        tc_widget_set_visible(button.c_widget(), false);
        assert(pointer_event(document, TC_UI_POINTER_DOWN, x, y) == TC_UI_EVENT_IGNORED);
        assert(button_clicks == 2);

        auto& tabs = ui.make_root<TabView>("tabs");
        auto& first_page = ui.make<Panel>("first");
        auto& second_page = ui.make<Panel>("second");
        tabs.add_page("First", first_page);
        tabs.add_page("Second", second_page);
        tabs.layout(document.get(), tc_ui_rect{0.0f, 50.0f, 240.0f, 120.0f});
        assert(tabs.focusable());
        assert(document.set_focus(tabs));
        assert(key_down(document, TC_UI_KEY_PAGE_DOWN) == TC_UI_EVENT_HANDLED);
        assert(tabs.selected_index() == 1);
        assert(key_down(document, TC_UI_KEY_HOME) == TC_UI_EVENT_HANDLED);
        assert(tabs.selected_index() == 0);

        auto& picker = ui.make_root<ColorPicker>();
        assert(picker.focusable());
        assert(document.set_focus(picker));
        const float old_hue = picker.model()->hue();
        assert(key_down(document, TC_UI_KEY_RIGHT) == TC_UI_EVENT_HANDLED);
        assert(picker.model()->hue() > old_hue);
    }

    void test_widget_signals_are_emitted_from_interactions() {
        int clicked_a = 0;
        int clicked_b = 0;
        int checkbox_changes = 0;
        bool last_checked = false;
        int slider_changes = 0;
        float last_slider_value = 0.0f;
        auto [document, ui] = WidgetFixture{};
        auto& root = ui.make_root<BoxLayout>(Orientation::Horizontal, "root");
        auto& button = ui.make<Button>("Run");
        auto& checkbox = ui.make<Checkbox>(false);
        auto& slider = ui.make<Slider>(0.0f);
        root.add_preferred_child(button);
        root.add_preferred_child(checkbox);
        root.add_stretch_child(slider);

        const size_t disconnected = button.clicked().connect([&clicked_a](Button&) { clicked_a += 1; });
        button.clicked().connect([&clicked_b](Button&) { clicked_b += 1; });
        assert(disconnected != 0);
        assert(button.clicked().disconnect(disconnected));

        checkbox.changed().connect([&checkbox_changes, &last_checked](Checkbox&, bool checked) {
            checkbox_changes += 1;
            last_checked = checked;
        });

        slider.changed().connect([&slider_changes, &last_slider_value](Slider&, float value) {
            slider_changes += 1;
            last_slider_value = value;
        });

        document.layout_roots(tc_ui_rect{0.0f, 0.0f, 260.0f, 40.0f});

        const float button_x = button.bounds().x + 4.0f;
        const float button_y = button.bounds().y + 4.0f;
        assert(pointer_event(document, TC_UI_POINTER_DOWN, button_x, button_y) == TC_UI_EVENT_HANDLED);
        assert(clicked_a == 0 && clicked_b == 0);
        assert(tc_widget_handle_eq(document.pointer_capture(), button.handle()));
        assert(pointer_event(document, TC_UI_POINTER_UP, button_x, button_y) == TC_UI_EVENT_HANDLED);
        assert(clicked_a == 0 && clicked_b == 1);
        assert(tc_widget_handle_is_invalid(document.pointer_capture()));

        const float check_x = checkbox.bounds().x + 4.0f;
        const float check_y = checkbox.bounds().y + 4.0f;
        assert(pointer_event(document, TC_UI_POINTER_DOWN, check_x, check_y) == TC_UI_EVENT_HANDLED);
        assert(!checkbox.checked() && checkbox_changes == 0);
        assert(tc_widget_handle_eq(document.pointer_capture(), checkbox.handle()));
        assert(pointer_event(document, TC_UI_POINTER_UP, check_x, check_y) == TC_UI_EVENT_HANDLED);
        assert(checkbox.checked() && checkbox_changes == 1 && last_checked);
        assert(tc_widget_handle_is_invalid(document.pointer_capture()));

        slider.set_value(0.25f);
        slider.set_value(0.25f);
        assert(slider_changes == 1);
        assert(near(last_slider_value, 0.25f));

        const float middle = slider.bounds().y + slider.bounds().height * 0.5f;
        const float right = slider.bounds().x + slider.bounds().width;
        assert(pointer_event(document, TC_UI_POINTER_DOWN, right, middle) == TC_UI_EVENT_HANDLED);
        assert(slider_changes == 2 && last_slider_value > 0.95f);
        assert(tc_widget_handle_eq(document.pointer_capture(), slider.handle()));

        const float outside = slider.bounds().x - 80.0f;
        assert(pointer_event(document, TC_UI_POINTER_MOVE, outside, middle) == TC_UI_EVENT_HANDLED);
        assert(slider_changes == 3 && near(last_slider_value, slider.min_value()));
        assert(near(slider.value(), slider.min_value()));
        assert(pointer_event(document, TC_UI_POINTER_UP, outside, middle) == TC_UI_EVENT_HANDLED);
        assert(tc_widget_handle_is_invalid(document.pointer_capture()));
    }

} // namespace termin_gui_native_test

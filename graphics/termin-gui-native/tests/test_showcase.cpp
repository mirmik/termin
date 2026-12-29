#include <termin/gui_native/showcase.hpp>

#include "widgets_test_support.hpp"

#include <algorithm>
#include <cstdio>
#include <string_view>

using namespace termin_gui_native_test;

namespace {

    void test_showcase_paints_menu_and_modal_over_content() {
        auto [document, ui] = WidgetFixture{};
        document.set_text_measurer(&test_text_measure, nullptr);
        ShowcaseRefs refs = build_showcase(document);

        assert(refs.progress);
        assert(refs.slider);
        assert(refs.toolbar);
        assert(refs.menu_bar);
        assert(refs.message_box);
        assert(refs.status_bar);
        assert(refs.checkbox);
        assert(refs.file_grid);
        assert(refs.list);
        assert(refs.tree);
        assert(refs.table);
        assert(refs.content_scroll);
        assert(refs.text_area);
        assert(refs.text_input);
        assert(refs.tabs);
        assert(refs.tabs->page_count() == 2);
        assert((refs.list->selection().selected_indices() == std::vector<size_t>{1}));
        assert(refs.tree->visible_count() == 3);
        assert(refs.table->model()->size() == 3);
        assert(refs.file_grid->model()->size() == 4);
        assert(refs.toolbar->model()->size() == 3);
        assert(refs.menu_bar->entries().size() == 2);
        assert(refs.status_bar->displayed_text() == "Ready | Native UI");
        assert(tc_ui_document_root_count(document.get()) == 1);

        refs.slider->set_value(0.75f);
        assert(refs.progress->value() == 0.75f);

        document.layout_roots(tc_ui_rect{0.0f, 0.0f, 800.0f, 600.0f});
        assert(refs.content_scroll->content_size().height >= refs.content_scroll->bounds().height);
        assert(refs.text_input->bounds().width > 0.0f);
        assert(refs.text_area->bounds().height > 0.0f);

        const auto first_item = refs.menu_bar->item_rects().at(0);
        assert(pointer_event(document, TC_UI_POINTER_DOWN, first_item.x + 2.0f, first_item.y + 2.0f) ==
               TC_UI_EVENT_HANDLED);
        assert(refs.menu_bar->menu_open());
        assert(document.overlay_count() == 1);
        assert(refs.message_box->show(document.get(), tc_ui_rect{0.0f, 0.0f, 800.0f, 600.0f}));
        assert(document.overlay_count() == 2);

        tc_ui_draw_list* draw_list = tc_ui_draw_list_create();
        tc_ui_paint_context* paint_context = tc_ui_paint_context_create(draw_list);
        document.paint(paint_context);

        std::vector<std::string_view> labels;
        size_t clip_depth = 0;
        bool clipped = false;
        for (size_t i = 0; i < tc_ui_draw_list_command_count(draw_list); ++i) {
            const auto* command = tc_ui_draw_list_command_at(draw_list, i);
            assert(command);
            if (command->type == TC_UI_DRAW_PUSH_CLIP) {
                clipped = true;
                ++clip_depth;
            } else if (command->type == TC_UI_DRAW_POP_CLIP) {
                assert(clip_depth > 0);
                --clip_depth;
            } else if (command->type == TC_UI_DRAW_TEXT && command->text) {
                labels.emplace_back(command->text);
            }
        }
        assert(clipped && clip_depth == 0);
        auto position = labels.begin();
        for (const char* label :
             {"Ready | Native UI", "New Scene", "Native Dialog", "Modal focus and result delivery"}) {
            position = std::find(position, labels.end(), label);
            if (position == labels.end()) {
                std::fprintf(stderr, "Showcase text missing or out of order: %s\n", label);
                std::abort();
            }
            ++position;
        }

        tc_ui_paint_context_destroy(paint_context);
        tc_ui_draw_list_destroy(draw_list);
    }

} // namespace

int main() {
    test_showcase_paints_menu_and_modal_over_content();
    return EXIT_SUCCESS;
}

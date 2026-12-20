#pragma once

#include <cstddef>
#include <vector>

#include <termin/gui_native/tc_ui_document.h>

namespace termin::gui_native {

    // A marker in the command stream, recorded just inside a widget's own
    // transform and opacity scopes. No widget pointers survive the paint.
    struct UiWidgetPaint {
        tc_widget_handle widget;
        std::size_t command;
        tc_ui_rect bounds; // local during recording, clipped target pixels after lowering
        bool hidden = false;
    };

    struct UiDocumentPaint {
        tc_ui_document_handle document{};
        int width = 0;
        int height = 0;
        std::vector<UiWidgetPaint> widgets;
        bool rendered = false;
    };

    TERMIN_GUI_NATIVE_API void paint_document_with_markers(tc_ui_document_handle document,
                                                          tc_ui_paint_context* context,
                                                          std::vector<UiWidgetPaint>& markers);
} // namespace termin::gui_native

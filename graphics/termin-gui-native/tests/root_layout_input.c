#include <termin/gui_native/tc_ui_document.h>

// Only C can pass an out-of-range policy without an invalid C++ enum conversion.
bool test_set_root_layout_policy(tc_ui_document_handle document, int value) {
    return tc_ui_document_set_root_layout_policy(document, (tc_ui_root_layout_policy)value);
}

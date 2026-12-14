// tc_viewport_input_manager.h - Per-viewport input manager
// Dispatches input events to the viewport's scene input handlers
// and internal entities. No viewport lookup — viewport is known at construction.
#ifndef TC_VIEWPORT_INPUT_MANAGER_H
#define TC_VIEWPORT_INPUT_MANAGER_H

#include "render/tc_input_manager.h"
#include "render/tc_viewport_pool.h"
#include "render/termin_display_api.h"
#include "tc_types.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tc_viewport_input_manager tc_viewport_input_manager;

struct tc_viewport_input_manager {
    // Embedded tc_input_manager (must be first for casting)
    tc_input_manager base;

    // The viewport this manager handles
    tc_viewport_handle viewport;

    // Cursor tracking (for delta computation and mouse_button position)
    double last_cursor_x;
    double last_cursor_y;
    bool has_cursor;
    bool needs_focus_reset;

    // Private linked list of per-pointer positions used to compute deltas.
    void* pointer_states;
};

// Create viewport input manager and auto-attach to viewport
TERMIN_DISPLAY_API tc_viewport_input_manager* tc_viewport_input_manager_new(tc_viewport_handle viewport);

// Free viewport input manager (clears viewport's input_manager if still set)
TERMIN_DISPLAY_API void tc_viewport_input_manager_free(tc_viewport_input_manager* m);

typedef enum tc_viewport_input_result {
    TC_VIEWPORT_INPUT_UNAVAILABLE,
    TC_VIEWPORT_INPUT_UNHANDLED,
    TC_VIEWPORT_INPUT_HANDLED,
} tc_viewport_input_result;

// Dispatch through the attached runtime manager without display hit-testing or focus changes.
// Positions are viewport-local framebuffer pixels.
TERMIN_DISPLAY_API tc_viewport_input_result
tc_viewport_input_dispatch_mouse_move(tc_viewport_handle viewport, double x, double y);
TERMIN_DISPLAY_API tc_viewport_input_result tc_viewport_input_dispatch_mouse_button(
    tc_viewport_handle viewport, double x, double y, int button, int action, int mods, uint32_t click_count);
TERMIN_DISPLAY_API tc_viewport_input_result tc_viewport_input_dispatch_scroll(
    tc_viewport_handle viewport, double x, double y, double xoffset, double yoffset, int mods);
TERMIN_DISPLAY_API tc_viewport_input_result
tc_viewport_input_dispatch_key(tc_viewport_handle viewport, int key, int scancode, int action, int mods);

#ifdef __cplusplus
}
#endif

#endif // TC_VIEWPORT_INPUT_MANAGER_H

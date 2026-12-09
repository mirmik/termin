// tc_display.h - Display abstraction (render target with viewports)
#ifndef TC_DISPLAY_H
#define TC_DISPLAY_H

#include "core/tc_input_platform_services.h"
#include "render/tc_display_pool.h"
#include "render/tc_input_manager.h"
#include "render/tc_render_surface.h"
#include "render/tc_viewport.h"
#include "render/tc_viewport_pool.h"
#include "render/termin_display_api.h"
#include "tc_types.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Display Structure
// ============================================================================

// ============================================================================
// Display Lifecycle
// ============================================================================

TERMIN_DISPLAY_API tc_display_handle tc_display_new(const char* name, tc_render_surface* surface);
// Create a display-owned DisplayLinear surface on the active tgfx2 device.
// Initialize the display pool and acquire the graphics host before creating it.
// Create, render, read, resize and free on the rendering thread. Remove the
// display from its rendering manager and free it before releasing the device.
TERMIN_DISPLAY_API tc_display_handle tc_display_new_offscreen_current(int width, int height, const char* name);
// D3D11-only constructor for native texture sharing callers.
TERMIN_DISPLAY_API tc_display_handle tc_display_new_d3d11_offscreen_current(int width, int height, const char* name);
// Synchronously copy a rendered offscreen display on the active D3D11 or Vulkan
// device as opaque, sRGB BGRA8888 in top-left row order. Width and height must
// match the display. Destination size must include at least the last pixel;
// row padding is untouched. Render before reading and again after each resize.
TERMIN_DISPLAY_API bool tc_display_read_offscreen_bgra_current(tc_display_handle display,
                                                              int width,
                                                              int height,
                                                              uint8_t* destination,
                                                              size_t row_stride,
                                                              size_t destination_size);
TERMIN_DISPLAY_API bool tc_display_free(tc_display_handle display);

// ============================================================================
// Display Properties
// ============================================================================

TERMIN_DISPLAY_API void tc_display_set_name(tc_display_handle display, const char* name);
TERMIN_DISPLAY_API const char* tc_display_get_name(tc_display_handle display);

TERMIN_DISPLAY_API void tc_display_set_uuid(tc_display_handle display, const char* uuid);
TERMIN_DISPLAY_API const char* tc_display_get_uuid(tc_display_handle display);

TERMIN_DISPLAY_API void tc_display_set_editor_only(tc_display_handle display, bool editor_only);
TERMIN_DISPLAY_API bool tc_display_get_editor_only(tc_display_handle display);

TERMIN_DISPLAY_API void tc_display_set_enabled(tc_display_handle display, bool enabled);
TERMIN_DISPLAY_API bool tc_display_get_enabled(tc_display_handle display);

TERMIN_DISPLAY_API void tc_display_set_auto_remove_when_empty(tc_display_handle display, bool value);
TERMIN_DISPLAY_API bool tc_display_get_auto_remove_when_empty(tc_display_handle display);

TERMIN_DISPLAY_API bool tc_display_set_surface(tc_display_handle display, tc_render_surface* surface);
TERMIN_DISPLAY_API tc_render_surface* tc_display_get_surface(tc_display_handle display);
TERMIN_DISPLAY_API bool tc_display_resize(tc_display_handle display, int width, int height);
TERMIN_DISPLAY_API uint32_t tc_display_get_color_texture_id(tc_display_handle display);
TERMIN_DISPLAY_API uintptr_t tc_display_get_graphics_domain_key(tc_display_handle display);
TERMIN_DISPLAY_API bool tc_display_validate_output(tc_display_handle display,
                                                   uintptr_t expected_graphics_domain_key,
                                                   uint32_t* color_texture_id);

// ============================================================================
// Display Input Endpoint (pixel coordinates, origin top-left)
// ============================================================================

TERMIN_DISPLAY_API tc_input_manager* tc_display_get_input_manager(tc_display_handle display);
TERMIN_DISPLAY_API bool tc_display_dispatch_pointer(
    tc_display_handle display, uint64_t pointer_id, int device, int phase, double x, double y, float pressure);
TERMIN_DISPLAY_API bool tc_display_dispatch_pointer_move(tc_display_handle display, double x, double y);
TERMIN_DISPLAY_API bool tc_display_dispatch_pointer_button(
    tc_display_handle display, double x, double y, int button, int action, int mods, uint32_t click_count);
TERMIN_DISPLAY_API bool
tc_display_dispatch_wheel(tc_display_handle display, double x, double y, double wheel_x, double wheel_y, int mods);
TERMIN_DISPLAY_API bool tc_display_dispatch_key(tc_display_handle display, int key, int scancode, int action, int mods);
TERMIN_DISPLAY_API bool tc_display_dispatch_text(tc_display_handle display, uint32_t codepoint);
TERMIN_DISPLAY_API bool tc_display_dispatch_text_utf8(tc_display_handle display, const char* text_utf8);
TERMIN_DISPLAY_API bool tc_display_dispatch_focus_lost(tc_display_handle display);
TERMIN_DISPLAY_API bool tc_display_set_input_platform_services(tc_display_handle display,
                                                               const tc_input_platform_services* services);

// Get display size in pixels (delegates to surface)
TERMIN_DISPLAY_API void tc_display_get_size(tc_display_handle display, int* width, int* height);

// ============================================================================
// Viewport Management
// ============================================================================

// Add viewport to display
TERMIN_DISPLAY_API void tc_display_add_viewport(tc_display_handle display, tc_viewport_handle viewport);

// Remove viewport from display
TERMIN_DISPLAY_API void tc_display_remove_viewport(tc_display_handle display, tc_viewport_handle viewport);

// Get viewport count
TERMIN_DISPLAY_API size_t tc_display_get_viewport_count(tc_display_handle display);

// Get first viewport (for iteration)
TERMIN_DISPLAY_API tc_viewport_handle tc_display_get_first_viewport(tc_display_handle display);

// Get viewport by index (O(n) - use iteration for performance)
TERMIN_DISPLAY_API tc_viewport_handle tc_display_get_viewport_at_index(tc_display_handle display, size_t index);

// ============================================================================
// Viewport Lookup by Coordinates
// ============================================================================

// Find viewport at normalized coordinates (0..1), origin bottom-left (OpenGL convention)
// For screen coordinates (origin top-left), use tc_display_viewport_at_screen
// Returns viewport with highest depth if multiple overlap, invalid handle if none
TERMIN_DISPLAY_API tc_viewport_handle tc_display_viewport_at(tc_display_handle display, float x, float y);

// Find the enabled viewport of highest depth at a top-left framebuffer pixel.
// Uses the presented pixel rect, including camera fitting. Right and bottom edges are exclusive.
TERMIN_DISPLAY_API tc_viewport_handle tc_display_viewport_at_screen(tc_display_handle display, float px, float py);

// ============================================================================
// Pixel Rect Updates
// ============================================================================

// Update pixel_rect for all viewports based on current display size
TERMIN_DISPLAY_API void tc_display_update_all_pixel_rects(tc_display_handle display);

// ============================================================================
// Internal: Resize Handler
// ============================================================================

// Called when surface resizes - updates all viewport pixel_rects
// This is set as the surface's on_resize callback automatically
void tc_display_on_surface_resize(tc_render_surface* surface, int width, int height, void* userdata);

#ifdef __cplusplus
}
#endif

#endif // TC_DISPLAY_H

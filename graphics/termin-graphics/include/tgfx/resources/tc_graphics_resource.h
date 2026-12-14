#pragma once

#include <tcbase/tc_binding_types.h>

// Borrowed record identity. Handles alone are local to their typed registry.
typedef enum tc_graphics_resource_kind {
    TC_GRAPHICS_MESH = 1,
    TC_GRAPHICS_MATERIAL,
    TC_GRAPHICS_TEXTURE
} tc_graphics_resource_kind;

typedef struct tc_graphics_resource {
    tc_graphics_resource_kind kind;
    tc_handle handle;
} tc_graphics_resource;

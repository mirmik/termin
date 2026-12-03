// tc_camera_capability.c - Camera capability implementation
#include "core/tc_camera_capability.h"
#include <stdlib.h>

typedef struct tc_camera_capability_entry {
    tc_camera_capability public_capability;
    tc_camera_pixel_size_fn pixel_size;
} tc_camera_capability_entry;

static void tc_camera_capability_destroy(void* cap_ptr) {
    free(cap_ptr);
}

tc_component_cap_id tc_camera_capability_id(void) {
    static tc_component_cap_id camera_cap = TC_COMPONENT_CAPABILITY_INVALID_ID;
    if (camera_cap == TC_COMPONENT_CAPABILITY_INVALID_ID) {
        camera_cap = tc_component_capability_register_with_destructor("camera", tc_camera_capability_destroy);
    }
    return camera_cap;
}

bool tc_camera_capability_attach(tc_component* c, const tc_camera_vtable* vtable, void* userdata) {
    if (!c || !vtable)
        return false;

    tc_camera_capability_entry* cap = tc_component_get_capability(c, tc_camera_capability_id());
    if (!cap) {
        cap = calloc(1, sizeof(*cap));
        if (!cap)
            return false;
        if (!tc_component_attach_capability(c, tc_camera_capability_id(), cap)) {
            free(cap);
            return false;
        }
    }

    cap->public_capability.vtable = vtable;
    cap->public_capability.userdata = userdata;
    cap->pixel_size = NULL;
    return true;
}

const tc_camera_capability* tc_camera_capability_get(const tc_component* c) {
    if (!c)
        return NULL;
    const tc_camera_capability_entry* cap = tc_component_get_capability(c, tc_camera_capability_id());
    return cap ? &cap->public_capability : NULL;
}

bool tc_camera_capability_set_pixel_size_query(tc_component* c, tc_camera_pixel_size_fn query) {
    tc_camera_capability_entry* cap = c ? tc_component_get_capability(c, tc_camera_capability_id()) : NULL;
    if (!cap)
        return false;
    cap->pixel_size = query;
    return true;
}

bool tc_camera_capability_get_pixel_size(const tc_component* c, int* width, int* height) {
    const tc_camera_capability_entry* cap = c ? tc_component_get_capability(c, tc_camera_capability_id()) : NULL;
    return cap && cap->pixel_size && width && height &&
           cap->pixel_size(cap->public_capability.userdata, width, height);
}

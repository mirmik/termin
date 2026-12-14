#ifndef TC_DRAWABLE_CAPABILITY_H
#define TC_DRAWABLE_CAPABILITY_H

#include "core/tc_component_capability.h"
#include <tgfx/resources/tc_mesh.h>

#ifdef __cplusplus
extern "C" {
#endif

struct tc_component;
struct tc_drawable_vtable;

// Optional owner-side query. Borrow the receiver's mesh without loading it
// or enumerating draw items. The argument is the attached drawable userdata.
typedef tc_mesh_handle (*tc_lightmap_source_fn)(void* userdata);

typedef struct tc_drawable_capability {
    const struct tc_drawable_vtable* vtable;
    void* userdata;
    tc_lightmap_source_fn lightmap_source;
} tc_drawable_capability;

TC_API tc_component_cap_id tc_drawable_capability_id(void);
TC_API bool
tc_drawable_capability_attach(struct tc_component* c, const struct tc_drawable_vtable* vtable, void* userdata);
TC_API const tc_drawable_capability* tc_drawable_capability_get(const struct tc_component* c);
TC_API void tc_drawable_set_lightmap_source(struct tc_component* c, tc_lightmap_source_fn source);

#ifdef __cplusplus
}
#endif

#endif

#pragma once

#include "core/tc_scene_render_state.h"

// Scene-local derived meshes. Bindings are borrowed from the attached, pinned version.
struct tc_scene_lightmaps* tc_scene_lightmaps_create(const tc_lightmap_binding* bindings,
                                                     size_t count);
void tc_scene_lightmaps_destroy(struct tc_scene_lightmaps* maps);

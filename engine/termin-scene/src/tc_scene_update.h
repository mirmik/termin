#pragma once

#include "core/tc_scene.h"

#ifdef __cplusplus
extern "C" {
#endif

// Keep exceptions inside C++ frames. The scheduler still owns its snapshots,
// temporary references and profiler sections while a callback is running.
typedef struct tc_scene_update_error tc_scene_update_error;

void tc_scene_run_frame(tc_scene_handle h, double dt, bool editor_mode, tc_scene_update_error* error);
bool tc_scene_try_start(tc_component* c, tc_scene_update_error* error);
bool tc_scene_try_update(tc_component* c, float dt, tc_component_lifecycle_stage stage, tc_scene_update_error* error);

#ifdef __cplusplus
}
#endif

#pragma once

#include <core/tc_scene.h>
#include <termin_scene/termin_scene.h>

#ifdef __cplusplus
extern "C" {
#endif

// Serialized with allocation, destruction and diagnostics. Owner identity is
// the stable address of a native manager or outstanding job. Never export it
// to scripts. NULL denotes a standalone scene. A job returns exclusive access
// before its owner is changed, including on failure or cancellation.
TERMIN_SCENE_API bool tc_scene_delegate(tc_scene_handle scene, void* job);
TERMIN_SCENE_API bool tc_scene_register_owner(tc_scene_handle scene, void* previous,
                                               void* manager, tc_scene_work_callback notify);
TERMIN_SCENE_API bool tc_scene_release_owner(tc_scene_handle scene, void* owner);
TERMIN_SCENE_API bool tc_scene_pool_try_shutdown(void);

#ifdef __cplusplus
}
#endif

// tc_collision_world.h - C API for collision world
// Implementation in cpp/termin/collision/collision_world_c.cpp
#ifndef TC_COLLISION_WORLD_H
#define TC_COLLISION_WORLD_H

#include "core/tc_scene_extension.h"
#include "core/tc_scene_pool.h"
#include "core/tc_component_capability.h"
#include "tc_types.h"
#include "termin_collision/termin_collision.h"

#ifdef __cplusplus
extern "C" {
#endif

// Opaque handle to collision world (C++ CollisionWorld*)
typedef void tc_collision_world;

// Function pointer types for collision world allocation
typedef tc_collision_world* (*tc_collision_world_alloc_fn)(void);
typedef void (*tc_collision_world_free_fn)(tc_collision_world* cw);

// Register collision world allocator/deallocator functions
// Called by termin_collision during initialization.
TERMIN_COLLISION_API void tc_collision_world_set_allocator(tc_collision_world_alloc_fn alloc_fn,
                                                           tc_collision_world_free_fn free_fn);

// Internal functions used by tc_scene.c (use registered allocators)
TERMIN_COLLISION_API tc_collision_world* tc_collision_world_new(void);
TERMIN_COLLISION_API void tc_collision_world_free(tc_collision_world* cw);
TERMIN_COLLISION_API void tc_collision_world_bind_scene(tc_collision_world* cw, tc_scene_handle scene);

// Register builtin collision-world extension type in scene-extension registry.
// Safe to call multiple times.
TERMIN_COLLISION_API void tc_collision_world_extension_init(void);

// Scene-extension access helpers for collision world storage.
TERMIN_COLLISION_API tc_collision_world* tc_collision_world_get_scene(tc_scene_handle scene);
TERMIN_COLLISION_API tc_collision_world* tc_collision_world_ensure_scene(tc_scene_handle scene);
TERMIN_COLLISION_API bool tc_collision_world_set_scene(tc_scene_handle scene, tc_collision_world* cw);

typedef void tc_attached_collider;

// Scene-local providers materialize their shape when an inactive scene is queried.
typedef struct tc_collision_shape_source {
    void (*prepare)(tc_component* component);
    // Borrowed shape in its current entity transform, or NULL if unavailable.
    const tc_attached_collider* (*get_attached_collider)(tc_component* component);
} tc_collision_shape_source;

TERMIN_COLLISION_API tc_component_cap_id tc_collision_shape_source_capability(void);

// Refresh broad-phase data for all colliders after entity transforms changed.
TERMIN_COLLISION_API void tc_collision_world_update_all(tc_collision_world* cw);

#ifdef __cplusplus
}
#endif

#endif // TC_COLLISION_WORLD_H

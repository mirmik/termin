#pragma once

#include <core/tc_scene.h>
#include <termin/engine/termin_engine_api.hpp>
#include <tgfx/resources/tc_graphics_resource.h>

#ifdef __cplusplus
extern "C" {
#endif

// Owned, mutable on one thread. A set retains records, never payload versions.
// Release before shutting down the resource registries.
typedef struct tc_resource_set tc_resource_set;
TERMIN_ENGINE_API tc_resource_set* tc_resource_set_new(void);
TERMIN_ENGINE_API void tc_resource_set_free(tc_resource_set* set);
TERMIN_ENGINE_API size_t tc_resource_set_size(const tc_resource_set* set);
// Copies a borrowed key. Order is unspecified and may change after removal.
TERMIN_ENGINE_API bool tc_resource_set_at(const tc_resource_set* set, size_t index, tc_graphics_resource* out);
TERMIN_ENGINE_API bool tc_resource_set_contains(const tc_resource_set* set, tc_graphics_resource ref);
// Adding an existing record succeeds. Invalid or stale handles are rejected.
TERMIN_ENGINE_API bool tc_resource_set_add(tc_resource_set* set, tc_graphics_resource ref);
TERMIN_ENGINE_API bool tc_resource_set_remove(tc_resource_set* set, tc_graphics_resource ref);

// Returns an owned set or NULL on failure. Call with exclusive access to the
// populated scene. Does not activate the scene, resolve dependencies or load.
TERMIN_ENGINE_API tc_resource_set* tc_scene_collect_resources(tc_scene_handle scene);

// Optional runtime type binding. An override can call the default traversal.
// The component and destination are borrowed for this call only.
#define TC_COMPONENT_RESOURCE_BINDING "termin.component.collect_resources"
typedef struct tc_component_resource_binding {
    bool (*collect)(tc_component* component, tc_resource_set* destination);
} tc_component_resource_binding;
TERMIN_ENGINE_API bool tc_component_collect_inspect_resources(tc_component* component, tc_resource_set* destination);

#ifdef __cplusplus
}
#endif

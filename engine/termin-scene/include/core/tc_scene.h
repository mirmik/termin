// tc_scene.h - Scene (owns entity pool + component scheduler)
#ifndef TC_SCENE_H
#define TC_SCENE_H

#include "core/tc_component.h"
#include "core/tc_component_capability.h"
#include "core/tc_entity_pool.h"
#include "core/tc_scene_pool.h"
#include "tc_types.h"
#include "tc_value.h"
#include <tcbase/tc_event.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Scene Mode
// ============================================================================

typedef enum tc_scene_mode {
    TC_SCENE_MODE_INACTIVE = 0, // Editable and serializable, with passive component membership
    TC_SCENE_MODE_STOP = 1,     // Active, with editor updates
    TC_SCENE_MODE_PLAY = 2      // Active and executing the simulation
} tc_scene_mode;

// ============================================================================
// Scene Events
// ============================================================================

#define TC_EVENT_SCENE_STRUCTURE_CHANGED "tc.scene.structure_changed"
#define TC_EVENT_SCENE_MODE_CHANGED "tc.scene.mode_changed"

typedef struct tc_scene_mode_changed_event {
    tc_scene_mode previous_mode;
    tc_scene_mode mode;
} tc_scene_mode_changed_event;

typedef enum tc_scene_structure_change_kind {
    TC_SCENE_STRUCTURE_ENTITY_CREATED = 1,
    TC_SCENE_STRUCTURE_ENTITY_DESTROYED = 2,
    TC_SCENE_STRUCTURE_PARENT_CHANGED = 3,
    TC_SCENE_STRUCTURE_COMPONENT_ADDED = 4,
    TC_SCENE_STRUCTURE_COMPONENT_REMOVED = 5,
    TC_SCENE_STRUCTURE_SIBLING_ORDER_CHANGED = 6,
    TC_SCENE_STRUCTURE_COMPONENT_ORDER_CHANGED = 7
} tc_scene_structure_change_kind;

typedef struct tc_scene_structure_changed_event {
    tc_scene_handle scene;
    tc_entity_id entity;
    tc_entity_id parent;
    tc_scene_structure_change_kind kind;
    const char* component_type;
} tc_scene_structure_changed_event;

TC_API tc_event_bus* tc_scene_event_bus(tc_scene_handle h);
TC_API void tc_scene_publish_event(tc_scene_handle h, const tc_event* event);

// ============================================================================
// Scene Creation / Destruction
// ============================================================================

// Create a new scene (allocates from global pool)
TC_API tc_scene_handle tc_scene_new(void);

// Create a new scene with a name
TC_API tc_scene_handle tc_scene_new_named(const char* name);

// Free a standalone scene. A borrowed handle cannot close an owned scene.
TC_API void tc_scene_free(tc_scene_handle h);

// Check if scene handle is valid and alive
TC_API bool tc_scene_alive(tc_scene_handle h);

// Get the entity pool owned by this scene
TC_API tc_entity_pool* tc_scene_entity_pool(tc_scene_handle h);

// Get the canonical generational handle of the entity pool owned by this scene.
TC_API tc_entity_pool_handle tc_scene_entity_pool_handle(tc_scene_handle h);

// ============================================================================
// Component Registration
// ============================================================================

// Register component for lifecycle management
// Adds to pending_start if not started
// Adds to update/fixed_update/late_update lists based on flags
TC_API void tc_scene_register_component(tc_scene_handle h, tc_component* c);

// Unregister component from lifecycle management
TC_API void tc_scene_unregister_component(tc_scene_handle h, tc_component* c);

// ============================================================================
// Update Loop
// ============================================================================

// Both modes require a finite, non-negative interval. Invalid frames are
// logged and skipped without consuming pending starts or accumulated time.
// Excess whole steps remain in the accumulator for subsequent updates.
#define TC_SCENE_MAX_FIXED_STEPS_PER_UPDATE 1024

// In PLAY, executes the full simulation update cycle:
// 1. Process pending_start (call start() on enabled components)
// 2. Fixed update loop (accumulator-based)
// 3. Regular update
// 4. Scene extension update hooks
// 5. Late update
TC_API void tc_scene_update(tc_scene_handle h, double dt);

// In STOP, runs the editor update for components with active_in_editor=true.
TC_API void tc_scene_editor_update(tc_scene_handle h, double dt);

// Non-consuming scheduler state. Scene mutation and these queries are confined
// to the scene owner thread; the callback may only notify the host event loop.
typedef struct tc_scene_work_state {
    bool pending_update;
    bool continuous_update;
    bool render_requested;
} tc_scene_work_state;
typedef void (*tc_scene_work_callback)(void* userdata);
TC_API tc_scene_work_state tc_scene_get_work_state(tc_scene_handle h);
TC_API void tc_scene_set_work_callback(tc_scene_handle h, tc_scene_work_callback callback, void* userdata);
TC_API void tc_scene_notify_work_changed(tc_scene_handle h);
// Explicit continuous activity, paired by an owner (including C++ RAII owners).
TC_API void tc_scene_acquire_update_request(tc_scene_handle h);
TC_API void tc_scene_release_update_request(tc_scene_handle h);

// Scene-local render invalidation. The revision survives consumption of the
// request, so inactive outputs can catch up when they are used again.
TC_API void tc_scene_request_render(tc_scene_handle h);
TC_API uint64_t tc_scene_render_revision(tc_scene_handle h);
// Schedule a frame for narrower work, such as a change to one render target.
TC_API void tc_scene_request_frame(tc_scene_handle h);
TC_API bool tc_scene_consume_render_request(tc_scene_handle h);

// Request editor startup. Delivered immediately in STOP or on the next entry into STOP.
TC_API void tc_scene_notify_editor_start(tc_scene_handle h);

// Reconcile component membership with an INACTIVE scene (idempotent).
TC_API void tc_scene_notify_scene_inactive(tc_scene_handle h);

// Reconcile component membership with a STOP or PLAY scene (idempotent).
TC_API void tc_scene_notify_scene_active(tc_scene_handle h);

// ============================================================================
// Fixed Timestep Configuration
// ============================================================================

// A positive, finite step must also fit in the float passed to components.
TC_API double tc_scene_fixed_timestep(tc_scene_handle h);
TC_API void tc_scene_set_fixed_timestep(tc_scene_handle h, double dt);

// Runtime simulation-time multiplier. Values must be finite and non-negative.
// Editor-only lifecycle updates deliberately remain on unscaled wall time.
TC_API double tc_scene_time_scale(tc_scene_handle h);
TC_API void tc_scene_set_time_scale(tc_scene_handle h, double scale);

TC_API double tc_scene_accumulated_time(tc_scene_handle h);
TC_API void tc_scene_reset_accumulated_time(tc_scene_handle h);

// ============================================================================
// Component Queries
// ============================================================================

TC_API size_t tc_scene_entity_count(tc_scene_handle h);
TC_API size_t tc_scene_pending_start_count(tc_scene_handle h);
TC_API uint64_t tc_scene_pending_start_scan_count(tc_scene_handle h);
TC_API uint64_t tc_scene_pending_start_visit_count(tc_scene_handle h);
TC_API size_t tc_scene_update_list_count(tc_scene_handle h);
TC_API size_t tc_scene_fixed_update_list_count(tc_scene_handle h);
TC_API size_t tc_scene_late_update_list_count(tc_scene_handle h);

// ============================================================================
// Entity Queries
// ============================================================================

// Find entity by name in scene's pool
// Returns invalid entity id if not found
TC_API tc_entity_id tc_scene_find_entity_by_name(tc_scene_handle h, const char* name);

// ============================================================================
// Component Type Lists (intrusive linked lists by type_name)
// ============================================================================

// Get first component of given type (head of intrusive list)
// Returns NULL if no components of that type
TC_API tc_component* tc_scene_first_component_of_type(tc_scene_handle h, const char* type_name);

// Iterate: use component->type_next to get next component of same type
// Example:
//   for (tc_component* c = tc_scene_first_component_of_type(h, "LightComponent");
//        c != NULL; c = c->type_next) { ... }

// Count components of a type (O(n) - iterates the list)
TC_API size_t tc_scene_count_components_of_type(tc_scene_handle h, const char* type_name);

// Callback for iterating components. Return true to continue, false to stop.
typedef bool (*tc_component_iter_fn)(tc_component* c, void* user_data);

// Iterate all components of a type with callback (no allocations)
TC_API void tc_scene_foreach_component_of_type(tc_scene_handle h,
                                               const char* type_name,
                                               tc_component_iter_fn callback,
                                               void* user_data);

// ============================================================================
// Drawable Component Iteration
// ============================================================================

typedef enum tc_scene_component_filter_flags {
    TC_SCENE_FILTER_NONE = 0,
    TC_SCENE_FILTER_ENABLED = 1 << 0,
    TC_SCENE_FILTER_VISIBLE = 1 << 1,
    TC_SCENE_FILTER_ENTITY_ENABLED = 1 << 2,
    TC_SCENE_FILTER_ACTIVE_IN_EDITOR = 1 << 3
} tc_scene_component_filter_flags;

// Iterate all components with a registered capability.
// filter_flags: combination of tc_scene_component_filter_flags.
TC_API void tc_scene_foreach_with_capability(
    tc_scene_handle h, tc_component_cap_id cap_id, tc_component_iter_fn callback, void* user_data, int filter_flags);

// Get number of components currently indexed for a capability in the scene.
TC_API size_t tc_scene_capability_count(tc_scene_handle h, tc_component_cap_id cap_id);

// Rebuild capability membership links for one component already registered in the scene.
// Does not affect lifecycle/update/type lists.
TC_API void tc_scene_reindex_component_capabilities(tc_scene_handle h, tc_component* c);

// Rebuild membership link for one component capability already registered in the scene.
// Does not affect lifecycle/update/type lists or other capabilities.
TC_API void tc_scene_reindex_component_capability(tc_scene_handle h, tc_component* c, tc_component_cap_id cap_id);

// Remove one component capability from the scene index without changing the
// component's capability payload or mask. Capability mutation uses this to
// preserve intrusive links until the scene has repaired its index.
TC_API void tc_scene_unindex_component_capability(tc_scene_handle h, tc_component* c, tc_component_cap_id cap_id);

// ============================================================================
// Component Type Enumeration
// ============================================================================

// Info for one component type in a scene
typedef struct tc_scene_component_type {
    const char* type_name; // Interned string, valid while scene exists
    size_t count;          // Number of components of this type
} tc_scene_component_type;

// Get all component types present in scene with their counts
// Returns array of tc_scene_component_type (caller must free)
// Sets *out_count to number of types
TC_API tc_scene_component_type* tc_scene_get_all_component_types(tc_scene_handle h, size_t* out_count);

// ============================================================================
// Scene Mode
// ============================================================================

// Get/set scene mode (INACTIVE, STOP, PLAY)
TC_API tc_scene_mode tc_scene_get_mode(tc_scene_handle h);
TC_API bool tc_scene_is_active(tc_scene_handle h);
TC_API bool tc_scene_is_playing(tc_scene_handle h);
TC_API void tc_scene_set_mode(tc_scene_handle h, tc_scene_mode mode);

// Scheduler integration for component state setters. Runtime state changes
// must use the component setter APIs so dormant pending-start queues are
// revisited only when startability can have changed.
TC_API void tc_scene_mark_component_startability_changed(tc_scene_handle h);

// ============================================================================
// Scene Name and UUID
// ============================================================================

TC_API const char* tc_scene_get_name(tc_scene_handle h);
TC_API void tc_scene_set_name(tc_scene_handle h, const char* name);

// Transient source file path. Not serialized into scene data.
TC_API const char* tc_scene_get_source_path(tc_scene_handle h);
TC_API void tc_scene_set_source_path(tc_scene_handle h, const char* path);

TC_API const char* tc_scene_get_uuid(tc_scene_handle h);
TC_API void tc_scene_set_uuid(tc_scene_handle h, const char* uuid);

// ============================================================================
// Metadata
// ============================================================================

// Get scene metadata (returns pointer to internal storage, do not free)
TC_API tc_value* tc_scene_get_metadata(tc_scene_handle h);

// Set scene metadata (takes ownership of value, frees previous)
TC_API void tc_scene_set_metadata(tc_scene_handle h, tc_value value);

// ============================================================================
// Render Lifecycle Notifications
// ============================================================================

#ifdef __cplusplus
}
#endif

#endif // TC_SCENE_H

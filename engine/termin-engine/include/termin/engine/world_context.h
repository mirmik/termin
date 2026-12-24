#ifndef TERMIN_ENGINE_WORLD_CONTEXT_H
#define TERMIN_ENGINE_WORLD_CONTEXT_H

#include <stdbool.h>
#include <stdint.h>

#include <termin/engine/termin_engine_api.hpp>
#include <termin/engine/world_controller.h>

#include <core/tc_component.h>
#include <core/tc_scene_pool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Register the engine-owned transient WorldContext scene extension. The type
// is process-owned, but instances are attached only by a live RuntimeSession.
TERMIN_ENGINE_API bool tc_world_context_scene_extension_init(void);

// WorldContext is an invalidatable reference-counted control block. Retained
// handles may outlive their RuntimeSession safely; they then report invalid.
TERMIN_ENGINE_API tc_world_context* tc_world_context_retain(tc_world_context* context);
TERMIN_ENGINE_API void tc_world_context_release(tc_world_context* context);
TERMIN_ENGINE_API bool tc_world_context_is_valid(const tc_world_context* context);
TERMIN_ENGINE_API uint64_t tc_world_context_generation(const tc_world_context* context);
TERMIN_ENGINE_API bool tc_world_context_generation_is_valid(const tc_world_context* context,
                                                             uint64_t generation);

// Returns the optional controller supervised by the live session. The result
// is borrowed from context and must not be retained past a validity check.
TERMIN_ENGINE_API tc_world_controller_instance*
tc_world_context_controller(const tc_world_context* context);

// Primary gameplay scene projection and deferred transition. A successful request
// is either already satisfied or queued for the next EngineCore safe point; it
// does not perform scene or rendering lifecycle work on the caller's stack.
// The session loader fills an absent scene before registration and activation.
TERMIN_ENGINE_API tc_scene_handle tc_world_context_primary_scene(const tc_world_context* context);
TERMIN_ENGINE_API bool tc_world_context_transition_to(tc_world_context* context,
                                                       const char* scene_identity);
TERMIN_ENGINE_API bool tc_world_context_preload_scene(tc_world_context* context,
                                                      const char* scene_identity);

// NULL policy means automatic collection. A custom selector receives a
// borrowed inactive scene and returns an owned set (NULL signals failure).
// The caller owns the policy handle and may free it after submitting a
// request. On successful creation, release(user) runs once after the last
// copy is dropped. Keep the module loaded through session teardown.
typedef struct tc_resource_set tc_resource_set;
typedef struct tc_scene_resource_policy tc_scene_resource_policy;
typedef tc_resource_set* (*tc_scene_resource_selector)(tc_scene_handle scene, void* user);
TERMIN_ENGINE_API tc_scene_resource_policy* tc_scene_resource_policy_skip(void);
TERMIN_ENGINE_API tc_scene_resource_policy* tc_scene_resource_policy_custom(
    tc_scene_resource_selector select, void* user, void (*release)(void*));
TERMIN_ENGINE_API void tc_scene_resource_policy_free(tc_scene_resource_policy* policy);
TERMIN_ENGINE_API bool tc_world_context_preload_scene_with_policy(
    tc_world_context* context, const char* identity, const tc_scene_resource_policy* policy);
TERMIN_ENGINE_API bool tc_world_context_transition_to_with_policy(
    tc_world_context* context, const char* identity, const tc_scene_resource_policy* policy);

// Load a fresh primary and retire the session-owned primary or inactive scene
// after activation. The identities may match. NULL selects automatic loading.
TERMIN_ENGINE_API bool tc_world_context_replace_scene(
    tc_world_context* context, const char* old_identity, const char* new_identity,
    const tc_scene_resource_policy* policy);

typedef enum tc_scene_load_state {
    TC_SCENE_LOAD_NONE, TC_SCENE_LOAD_QUEUED, TC_SCENE_LOAD_LOADING,
    TC_SCENE_LOAD_READY, TC_SCENE_LOAD_FAILED, TC_SCENE_LOAD_CANCELLED
} tc_scene_load_state;

typedef enum tc_scene_transition_state {
    TC_SCENE_TRANSITION_NONE, TC_SCENE_TRANSITION_PENDING, TC_SCENE_TRANSITION_SUCCEEDED,
    TC_SCENE_TRANSITION_FAILED, TC_SCENE_TRANSITION_CANCELLED
} tc_scene_transition_state;

typedef struct tc_scene_load_status {
    uint64_t id;
    const char* identity;
    tc_scene_load_state state;
    tc_scene_transition_state transition;
    const char* error;
    bool explicit_preload;
    bool pending;
} tc_scene_load_status;

// Independent copy of the last request, including both strings. Remains
// readable after a retry, session shutdown or release of the context.
// Returns NULL for a missing context or allocation failure.
TERMIN_ENGINE_API const tc_scene_load_status*
tc_world_context_scene_load_status(const tc_world_context* context);
TERMIN_ENGINE_API void tc_scene_load_status_release(const tc_scene_load_status* status);

// Acquire a context through the transient scene extension. The caller owns one
// reference and must release it. The require variants additionally log an
// actionable error naming the consumer.
TERMIN_ENGINE_API tc_world_context* tc_world_context_acquire_from_scene(tc_scene_handle scene);
TERMIN_ENGINE_API tc_world_context* tc_world_context_require_from_scene(tc_scene_handle scene,
                                                                        const char* consumer);
TERMIN_ENGINE_API tc_world_context* tc_world_context_acquire_from_component(const struct tc_component* component);
TERMIN_ENGINE_API tc_world_context* tc_world_context_require_from_component(const struct tc_component* component,
                                                                            const char* consumer);

#ifdef __cplusplus
}
#endif

#endif // TERMIN_ENGINE_WORLD_CONTEXT_H

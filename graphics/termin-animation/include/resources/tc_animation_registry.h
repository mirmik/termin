// tc_animation_registry.h - Global animation storage with pool + hash table
#pragma once

#include <tcbase/tc_resource.h>

#include "resources/tc_animation.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Lifecycle (called from tc_init/tc_shutdown)
// ============================================================================

TC_API void tc_animation_init(void);
TC_API void tc_animation_shutdown(void);

// ============================================================================
// Animation operations (handle-based API)
// ============================================================================

// Create a new animation with given UUID (or auto-generate if NULL)
TC_API tc_animation_handle tc_animation_create(const char* uuid);

// Find animation by UUID
TC_API tc_animation_handle tc_animation_find(const char* uuid);

// Find animation by name
TC_API tc_animation_handle tc_animation_find_by_name(const char* name);

// Get existing animation or create new one if not found
TC_API tc_animation_handle tc_animation_get_or_create(const char* uuid);

// Declare an animation that will be loaded lazily
TC_API tc_animation_handle tc_animation_declare(const char* uuid, const char* name);

// Declare a new UUID with a dedicated loader, bypassing the process-wide bridge.
// The caller owns user_data until the resource is unpublished or destroyed.
// An existing UUID is never rebound.
TC_API tc_animation_handle tc_animation_declare_with_loader(
    const char* uuid, const char* name, tc_resource_loader_fn loader, void* user_data);

// Get animation data by handle
TC_API tc_animation* tc_animation_get(tc_animation_handle h);
// Remove lookup entries while existing owners retain their pool slot.
TC_API bool tc_animation_unpublish(tc_animation_handle h);

// Check if handle is valid
TC_API bool tc_animation_is_valid(tc_animation_handle h);

// Destroy animation by handle
TC_API bool tc_animation_destroy(tc_animation_handle h);

// Check if animation exists by UUID
TC_API bool tc_animation_contains(const char* uuid);

// Get number of animations
TC_API size_t tc_animation_count(void);

// Check if animation data is loaded
TC_API bool tc_animation_is_loaded(tc_animation_handle h);

// Ensure animation is loaded
TC_API bool tc_animation_ensure_loaded(tc_animation_handle h);

// ============================================================================
// Animation data operations
// ============================================================================

// Get channel by index
TC_API const tc_animation_channel* tc_animation_get_channel(const tc_animation* anim, size_t index);

// Find channel by target name (-1 if not found)
TC_API int tc_animation_find_channel(const tc_animation* anim, const char* target_name);

typedef struct tc_animation_channel_desc {
    const char* target_name;
    const tc_keyframe_vec3* translation_keys;
    size_t translation_count;
    const tc_keyframe_quat* rotation_keys;
    size_t rotation_count;
    const tc_keyframe_scalar* scale_keys;
    size_t scale_count;
} tc_animation_channel_desc;

// Atomically replace legacy channels with a deep copy of descriptors. Existing
// channels and bulk tracks remain intact when validation or allocation fails.
// A successful replacement clears bulk tracks so one clip has one authoritative
// payload model.
TC_API bool tc_animation_replace_channels(tc_animation* anim,
                                          const tc_animation_channel_desc* channels,
                                          size_t count);

// Atomically replace all bulk tracks. The old channels/tracks remain intact if
// validation or allocation fails. A successful replacement clears legacy
// channels so one clip has one authoritative payload model.
TC_API bool tc_animation_replace_tracks(tc_animation* anim,
                                        const tc_animation_track_desc* tracks,
                                        size_t count);

// Publish a complete clip after validating and copying its payload off-registry.
// Invalid input leaves both existing clips and lazy declarations unchanged and
// never creates a registry entry. UUID must fit TC_UUID_SIZE (including NUL);
// NULL/empty UUID generates a new identity. TPS must be finite and positive,
// resulting duration finite, and channel names shorter than TC_CHANNEL_NAME_MAX.
// Success preserves an existing handle and resource header identity/refcount,
// replaces name/TPS/loop/payload, marks loaded and increments version once.
TC_API tc_animation_handle tc_animation_publish_tracks(const char* uuid,
                                                       const char* name,
                                                       double tps,
                                                       bool loop,
                                                       const tc_animation_track_desc* tracks,
                                                       size_t count);
TC_API tc_animation_handle tc_animation_publish_channels(const char* uuid,
                                                         const char* name,
                                                         double tps,
                                                         bool loop,
                                                         const tc_animation_channel_desc* channels,
                                                         size_t count);

TC_API const tc_animation_track* tc_animation_get_track(const tc_animation* anim, size_t index);

// Sample LINEAR or STEP at a time expressed in animation ticks. CUBIC_SPLINE
// is preserved but returns false with an error log. The TRS sampler returns
// a typed value. For morphs pass storage for exactly weights.component_count
// floats. Neither sampler changes the output on failure.
TC_API bool tc_animation_track_sample(const tc_animation_track* track,
                                      double t_ticks,
                                      tc_animation_track_sample_result* out_sample);
TC_API bool tc_animation_track_sample_weights(const tc_animation_track* track,
                                              double t_ticks,
                                              float* out_weights,
                                              size_t component_count);

// Recompute animation duration from the active legacy channels or bulk tracks.
TC_API void tc_animation_recompute_duration(tc_animation* anim);

// ============================================================================
// Animation info for debugging/inspection
// ============================================================================

typedef struct tc_animation_info {
    tc_animation_handle handle;
    char uuid[TC_UUID_SIZE];
    const char* name;
    uint32_t ref_count;
    uint32_t version;
    double duration;
    size_t channel_count;
    uint8_t is_loaded;
    uint8_t loop;
    uint8_t _pad[6];
} tc_animation_info;

TC_API tc_animation_info* tc_animation_get_all_info(size_t* count);

// ============================================================================
// Iteration
// ============================================================================

typedef bool (*tc_animation_iter_fn)(tc_animation_handle h, tc_animation* animation, void* user_data);
TC_API void tc_animation_foreach(tc_animation_iter_fn callback, void* user_data);

#ifdef __cplusplus
}
#endif

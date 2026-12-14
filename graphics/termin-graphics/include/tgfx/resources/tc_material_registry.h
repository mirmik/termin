// tc_material_registry.h - Material records and independently retained versions
#pragma once

#include "tgfx/resources/tc_material.h"
#include <tcbase/tc_resource_load.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Lifecycle (called from tc_init/tc_shutdown)
// ============================================================================

TGFX_API void tc_material_init(void);
TGFX_API void tc_material_shutdown(void);

// prepare builds a private candidate. commit must publish it against
// context->expected_version and consume it only on success. Unregister with
// tc_resource_load_unregister and join executors before registry teardown.
TGFX_API uint64_t tc_material_register_loader(tc_resource_load_provider provider);
TGFX_API tc_resource_load_result tc_material_request_load(tc_material_handle h, tc_resource_load_mode mode,
                                                          const tc_resource_load_context* parent,
                                                          tc_resource_load_ticket** pending);
TGFX_API tc_resource_load_result tc_material_enqueue_load(tc_material_handle h, tc_resource_load_ticket** pending);

// ============================================================================
// Material operations (handle-based API)
// ============================================================================

TGFX_API tc_material_handle tc_material_create(const char* uuid, const char* name);
TGFX_API tc_material_handle tc_material_find(const char* uuid);
TGFX_API tc_material_handle tc_material_find_by_name(const char* name);
TGFX_API tc_material_handle tc_material_get_or_create(const char* uuid, const char* name);
// A declaration retains catalog identity without shaders, textures or phases.
TGFX_API tc_material_handle tc_material_declare(const char* uuid, const char* name);
// Creation, copy and declaration transfer one owner. Lookup is weak.
TGFX_API bool tc_material_acquire(tc_material_handle h);
TGFX_API bool tc_material_release(tc_material_handle h);
TGFX_API bool tc_material_unpublish(tc_material_handle h);
TGFX_API bool tc_material_is_loaded(tc_material_handle h);
TGFX_API bool tc_material_ensure_loaded(tc_material_handle h);
TGFX_API uint32_t tc_material_version(tc_material_handle h);
// Each successful read retains one publication. read never loads. read_loaded
// may prepare synchronously. read_for_frame queues cold work without waiting.
TGFX_API const tc_material* tc_material_read(tc_material_handle h);
TGFX_API const tc_material* tc_material_read_loaded(tc_material_handle h);
TGFX_API const tc_material* tc_material_read_for_frame(tc_material_handle h);
TGFX_API const tc_material* tc_material_read_retain(const tc_material* version);
TGFX_API void tc_material_read_release(const tc_material* version);

// Uniforms are live within a publication. Existing reads see these writes.
// Serialize writes with rendering, other reads/writes and edits (including
// publication). No load, copy or version bump.
#define TC_MATERIAL_ALL_PHASES SIZE_MAX
TGFX_API bool tc_material_set_uniform_in_place(tc_material_handle h, size_t phase_index,
                                               const char* name, tc_uniform_type type, const void* value);

// Begin copies the current publication. For a first load use edit_empty(h, 0).
// Commit compares against the captured version and consumes the edit on success
// only. Keep the target and any directly assigned dependencies alive until then.
TGFX_API tc_material* tc_material_edit_begin(tc_material_handle h);
// Start a complete replacement without copying the old phases.
TGFX_API tc_material* tc_material_edit_empty(tc_material_handle h, uint32_t expected_version);
TGFX_API bool tc_material_edit_commit(tc_material* edit);
// On success also returns one read of the new version. Release with read_release.
TGFX_API const tc_material* tc_material_edit_commit_read(tc_material* edit);
TGFX_API void tc_material_edit_discard(tc_material* edit);

TGFX_API bool tc_material_is_valid(tc_material_handle h);
TGFX_API bool tc_material_destroy(tc_material_handle h);
TGFX_API bool tc_material_contains(const char* uuid);
TGFX_API size_t tc_material_count(void);
TGFX_API const char* tc_material_get_uuid_str(tc_material_handle h);
TGFX_API const char* tc_material_get_name_str(tc_material_handle h);
TGFX_API bool tc_material_set_name(tc_material_handle h, const char* name);

// ============================================================================
// Phase operations
// ============================================================================

TGFX_API tc_material_phase*
tc_material_add_phase(tc_material* mat, tc_shader_handle shader, const char* phase_mark, int priority);

TGFX_API bool tc_material_remove_phase(tc_material* mat, size_t index);

TGFX_API size_t tc_material_get_phases_for_mark(const tc_material* mat,
                                                const char* mark,
                                                const tc_material_phase** out_phases,
                                                size_t max_count);

TGFX_API size_t tc_material_get_phases_for_phase(const tc_material* mat,
                                                 tc_phase_mask phase,
                                                 const tc_material_phase** out_phases,
                                                 size_t max_count);

TGFX_API bool
tc_material_find_phase_ref(const tc_material_phase* phase, tc_material_handle* out_material, size_t* out_phase_index);

// ============================================================================
// Material info for debugging/inspection
// ============================================================================

typedef struct tc_material_info {
    tc_material_handle handle;
    char uuid[TC_UUID_SIZE];
    const char* name;
    uint32_t ref_count;
    uint32_t version;
    size_t phase_count;
    size_t texture_count;
    uint8_t is_loaded;
    uint8_t _pad[7];
} tc_material_info;

TGFX_API bool tc_material_get_info(tc_material_handle h, tc_material_info* out);
TGFX_API void tc_material_free_all_info(tc_material_info* infos);
TGFX_API tc_material_info* tc_material_get_all_info(size_t* count);

// ============================================================================
// Iteration
// ============================================================================

typedef bool (*tc_material_iter_fn)(tc_material_handle h, const tc_material* mat, void* user_data);
TGFX_API void tc_material_foreach(tc_material_iter_fn callback, void* user_data);

// ============================================================================
// Utility
// ============================================================================

TGFX_API tc_material_handle tc_material_copy(tc_material_handle src, const char* new_uuid);
// Copy exactly the caller's retained publication, without loading or looking
// up the source record. Success transfers one owner of the copy.
TGFX_API tc_material_handle tc_material_copy_version(const tc_material* source, const char* new_uuid);

// Replace authored content while preserving destination identity and ownership.
// Capture expected_version before building the temporary source.
TGFX_API bool tc_material_replace_content(tc_material_handle dst, uint32_t expected_version, tc_material_handle src);

#ifdef __cplusplus
}
#endif

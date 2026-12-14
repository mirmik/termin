// tc_shader_registry.h - Global shader storage with pool + hash table and variant support
#pragma once

#include "tgfx/resources/tc_shader.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Lifecycle (called from tc_init/tc_shutdown)
// ============================================================================

TGFX_API void tc_shader_init(void);
TGFX_API void tc_shader_shutdown(void);

// ============================================================================
// Shader operations (handle-based API)
// ============================================================================

// Returns one strong owner without publishing a blank initial version.
TGFX_API tc_shader_handle tc_shader_declare(const char* uuid);
TGFX_API tc_shader_handle tc_shader_create(const char* uuid);
TGFX_API tc_shader_handle tc_shader_find(const char* uuid);
TGFX_API tc_shader_handle tc_shader_find_by_hash(const char* source_hash);
TGFX_API tc_shader_handle tc_shader_find_by_name(const char* name);
TGFX_API tc_shader_handle tc_shader_get_or_create(const char* uuid);
// create, get_or_create and from_sources_desc return one strong owner.
// find and static registration return weak handles. Reads retain data only.
TGFX_API const tc_shader* tc_shader_read(tc_shader_handle h);
TGFX_API const tc_shader* tc_shader_read_retain(const tc_shader* data);
TGFX_API void tc_shader_read_release(const tc_shader* data);
TGFX_API uint32_t tc_shader_version(tc_shader_handle h);
TGFX_API uint32_t tc_shader_owner_count(tc_shader_handle h);
TGFX_API bool tc_shader_unpublish(tc_shader_handle h);

// Single-operation edits compare against one retained publication before
// cloning. The same publication guards the commit. A stale write fails.
// Features and layouts return true for an equivalent assignment.
TGFX_API bool tc_shader_update_features(tc_shader_handle h, uint32_t mask, uint32_t values);
static inline bool tc_shader_set_features(tc_shader_handle h, uint32_t features) {
    return tc_shader_update_features(h, UINT32_MAX, features);
}
TGFX_API bool tc_shader_update_material_ubo_layout(tc_shader_handle h,
                                                   const tc_material_ubo_entry* entries,
                                                   uint32_t count,
                                                   uint32_t block_size);
// Zero bindings clear the layout, including an explicit known-empty layout.
TGFX_API bool
tc_shader_update_resource_layout(tc_shader_handle h, const tc_shader_resource_binding* bindings, uint32_t count);
// Like the draft setters, these return true only for a change.
TGFX_API bool tc_shader_update_language(tc_shader_handle h, tc_shader_language language);
TGFX_API bool tc_shader_update_artifact_policy(tc_shader_handle h, tc_shader_artifact_policy policy);

TGFX_API tc_shader* tc_shader_edit_begin(tc_shader_handle h);
TGFX_API tc_shader* tc_shader_edit_empty(tc_shader_handle h, uint32_t expected);
TGFX_API bool tc_shader_edit_commit(tc_shader* edit);
TGFX_API const tc_shader* tc_shader_edit_commit_read(tc_shader* edit);
// Variant builds may finish after a reimport. If the source or destination
// changed, return the result with a fresh private identity, leaving the
// canonical variant untouched. Both functions consume the edit on success.
TGFX_API const tc_shader* tc_shader_edit_commit_variant(tc_shader* edit, const tc_shader* source);
TGFX_API const tc_shader* tc_shader_edit_commit_detached(tc_shader* edit);
TGFX_API void tc_shader_edit_discard(tc_shader* edit);

// Independent mutable copies for device reflection. Never published.
TGFX_API tc_shader* tc_shader_clone(const tc_shader* source);
TGFX_API void tc_shader_free_clone(tc_shader* copy);
TGFX_API bool tc_shader_is_valid(tc_shader_handle h);
// Acquire validates the generation and retains the record in one operation.
TGFX_API bool tc_shader_acquire(tc_shader_handle h);
TGFX_API bool tc_shader_release_handle(tc_shader_handle h);
// Explicit destruction fails while there are external owners.
TGFX_API bool tc_shader_destroy(tc_shader_handle h);
TGFX_API bool tc_shader_contains(const char* uuid);
TGFX_API size_t tc_shader_count(void);

// ============================================================================
// Shader source operations
// ============================================================================

typedef struct tc_shader_source_desc {
    const char* vertex_source;
    const char* fragment_source;
    const char* geometry_source;
    const char* name;
    const char* source_path;
    const char* vertex_entry;
    const char* fragment_entry;
    const char* geometry_entry;
} tc_shader_source_desc;

typedef struct tc_shader_create_desc {
    tc_shader_source_desc sources;
    const char* uuid;
    tc_shader_language language;
    tc_shader_artifact_policy artifact_policy;
    // Optional evaluator-only material program metadata. The registry copies
    // it before returning and includes it in hash-based identity.
    const tc_shader_surface_producer_desc* surface_producer;
    const tc_shader_contract_desc* declared_contract;
} tc_shader_create_desc;

TGFX_API bool tc_shader_set_sources(tc_shader* shader,
                                    const char* vertex_source,
                                    const char* fragment_source,
                                    const char* geometry_source,
                                    const char* name,
                                    const char* source_path);

TGFX_API bool tc_shader_set_sources_desc(tc_shader* shader, const tc_shader_source_desc* desc);

TGFX_API bool tc_shader_edit_set_desc(tc_shader* edit, const tc_shader_create_desc* desc);
TGFX_API tc_shader_handle tc_shader_from_sources_desc(const tc_shader_create_desc* desc);

// Register a shader with process-lifetime ownership. The registry holds
// a permanent ref on the returned handle — the shader will NOT be
// destroyed when external refs reach zero, so callers don't need to
// manage add_ref / release. Use this for engine-owned shaders whose
// source is a hardcoded C literal (Shadow/Depth/Id/Normal passes, Skybox,
// Bloom, Immediate etc.) and must outlive arbitrary pass re-creations.
//
// Returns the same handle on repeated calls with identical sources
// (hash-based dedup). The registry's eternal ref is installed exactly
// once per shader; subsequent calls are cheap hash lookups.
//
// NOT for material-authored shaders — those come from `.shader` files
// and want normal ref-counted lifetime via TcShader wrappers.
// Register a process-lifetime shader with an explicit source language and
// artifact policy. Authored and engine shaders must never infer GLSL merely
// because language metadata was omitted.
TGFX_API tc_shader_handle tc_shader_register_static_uuid_ex(const char* vertex_source,
                                                            const char* fragment_source,
                                                            const char* geometry_source,
                                                            const char* name,
                                                            const char* uuid,
                                                            tc_shader_language language,
                                                            tc_shader_artifact_policy artifact_policy);

// Same ownership semantics as tc_shader_register_static_uuid_ex(), with a
// complete source descriptor including optional explicit stage entry points.
TGFX_API tc_shader_handle tc_shader_register_static_desc(const tc_shader_create_desc* desc);

// Promote an already-registered shader to process-lifetime ownership.
// Installs the registry-held ref exactly once and returns false for a stale or
// invalid handle. This is the ownership counterpart for engine shaders whose
// sources and contracts must be assembled before they can become static.
TGFX_API bool tc_shader_retain_static(tc_shader_handle handle);

// ============================================================================
// Variant support
// ============================================================================

TGFX_API void tc_shader_set_variant_info(tc_shader* shader, tc_shader_handle original, tc_shader_variant_op op);

TGFX_API void tc_shader_set_variant_from_read(tc_shader* edit, const tc_shader* source, tc_shader_variant_op op);
TGFX_API bool tc_shader_variant_is_stale(tc_shader_handle variant);

TGFX_API void
tc_shader_make_variant_uuid(char* out_uuid, size_t out_size, const char* base_uuid, tc_shader_variant_op op);

// ============================================================================
// Shader info for debugging/inspection
// ============================================================================

typedef struct tc_shader_info {
    tc_shader_handle handle;
    char uuid[TC_UUID_SIZE];
    char source_hash[TC_SHADER_HASH_LEN];
    const char* name;
    const char* source_path;
    uint32_t ref_count;
    uint32_t version;
    uint32_t features;
    uint32_t language;
    uint32_t artifact_policy;
    size_t source_size;
    uint8_t is_variant;
    uint8_t variant_op;
    uint8_t has_geometry;
    uint8_t _pad;
} tc_shader_info;

TGFX_API tc_shader_info* tc_shader_get_all_info(size_t* count);

// ============================================================================
// Iteration
// ============================================================================

typedef bool (*tc_shader_iter_fn)(tc_shader_handle h, const tc_shader* shader, void* user_data);
// Each callback borrows a retained version.
TGFX_API void tc_shader_foreach(tc_shader_iter_fn callback, void* user_data);

// ============================================================================
// Destroy hooks
// ============================================================================
//
// Called once per published version on final release, outside the store lock.
#define TC_MAX_SHADER_DESTROY_HOOKS 16
typedef void (*tc_shader_destroy_hook_fn)(uint32_t index, uint32_t generation, uint32_t version, void* user_data);

// Do not edit subscriptions in a callback. Removal waits for all active
// calls to this subscription. Registration fails if the table is full.
TGFX_API bool tc_shader_registry_add_destroy_hook(tc_shader_destroy_hook_fn cb, void* user_data);
TGFX_API void tc_shader_registry_remove_destroy_hook(tc_shader_destroy_hook_fn cb, void* user_data);

#ifdef __cplusplus
}
#endif

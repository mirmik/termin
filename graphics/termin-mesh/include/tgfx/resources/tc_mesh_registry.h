// tc_mesh_registry.h - Global mesh storage with pool + hash table
#pragma once

#include "tgfx/resources/tc_mesh.h"
#include <tcbase/tc_resource_load.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Lifecycle (called from tc_init/tc_shutdown)
// ============================================================================

TGFX_API void tc_mesh_init(void);
TGFX_API void tc_mesh_shutdown(void);

// ============================================================================
// Mesh operations (handle-based API)
// ============================================================================

// create (exclusive), declare and get_or_create return one strong reference.
// find and find_by_name are weak. Release consumes one owner on success.
TGFX_API bool tc_mesh_acquire(tc_mesh_handle h);
TGFX_API bool tc_mesh_release(tc_mesh_handle h);
TGFX_API tc_mesh_handle tc_mesh_create(const char* uuid);
TGFX_API tc_mesh_handle tc_mesh_find(const char* uuid);
// Historical UUIDs resolve until the mesh is unpublished or destroyed.
TGFX_API bool tc_mesh_register_uuid_alias(const char* uuid, tc_mesh_handle target);
TGFX_API tc_mesh_handle tc_mesh_find_by_name(const char* name);
TGFX_API tc_mesh_handle tc_mesh_get_or_create(const char* uuid);
// Publish catalog metadata. An existing UUID keeps its handle and payload.
TGFX_API tc_mesh_handle tc_mesh_declare(const char* uuid, const char* name);
TGFX_API bool tc_mesh_is_loaded(tc_mesh_handle h);
TGFX_API bool tc_mesh_ensure_loaded(tc_mesh_handle h);
// Both reads return an independently retained version, or NULL. Only
// read_loaded invokes the synchronous provider. Pair each with read_release.
TGFX_API const tc_mesh* tc_mesh_read(tc_mesh_handle h);
TGFX_API const tc_mesh* tc_mesh_read_loaded(tc_mesh_handle h);
TGFX_API const tc_mesh* tc_mesh_read_retain(const tc_mesh* mesh);
TGFX_API void tc_mesh_read_release(const tc_mesh* mesh);
TGFX_API uint32_t tc_mesh_version(tc_mesh_handle h);
// Version that introduced this retained read's vertex/index buffers. Use
// with the handle generation for GPU storage, not for draw or section state.
// Returns zero for a null or standalone mesh.
TGFX_API uint32_t tc_mesh_buffer_version(const tc_mesh* mesh);
// Remove lookup entries while existing owners retain their pool slot.
TGFX_API bool tc_mesh_unpublish(tc_mesh_handle h);

// Registry queries load through a stable handle and reacquire the mesh after
// the loader returns. A destroyed/replaced handle fails without publishing a hit.
TGFX_API bool tc_mesh_raycast_handle(tc_mesh_handle h, const tc_mesh_ray* ray, tc_mesh_hit* out_hit);
TGFX_API bool tc_mesh_find_surface_edge_query_handle(tc_mesh_handle h,
                                                     const tc_mesh_surface_edge_query* query,
                                                     tc_mesh_surface_edge_hit* out_hit);
TGFX_API bool tc_mesh_find_nearest_surface_edge_metric_handle(
    tc_mesh_handle h, tc_vec3f point, tc_vec3f up, tc_vec3f metric, tc_mesh_surface_edge_hit* out_hit);

TGFX_API bool tc_mesh_is_valid(tc_mesh_handle h);
TGFX_API bool tc_mesh_destroy(tc_mesh_handle h);
TGFX_API bool tc_mesh_contains(const char* uuid);
TGFX_API size_t tc_mesh_count(void);

// ============================================================================
// Mesh info for debugging/inspection
// ============================================================================

typedef struct tc_mesh_info {
    tc_mesh_handle handle;
    char uuid[TC_UUID_SIZE];
    const char* name;
    uint32_t ref_count;
    uint32_t version;
    size_t vertex_count;
    size_t index_count;
    size_t stride;
    size_t memory_bytes;
    uint8_t is_loaded;
    uint8_t _pad[7];
} tc_mesh_info;

TGFX_API tc_mesh_info* tc_mesh_get_all_info(size_t* count);
TGFX_API void tc_mesh_free_all_info(tc_mesh_info* infos);

// ============================================================================
// Metadata is copied. name is interned until process cleanup.
TGFX_API bool tc_mesh_get_info(tc_mesh_handle h, tc_mesh_info* out);

// A hook observes final disposal of one published version, possibly on any
// executor after slot reuse. Only enqueue retirement here. Removal waits
// for running callbacks. Do not edit subscriptions from within a callback.
#define TC_MAX_MESH_DESTROY_HOOKS 16

typedef void (*tc_mesh_destroy_hook_fn)(tc_mesh_handle handle, uint32_t version, void* user_data);

TGFX_API bool tc_mesh_registry_add_destroy_hook(tc_mesh_destroy_hook_fn cb, void* user_data);
TGFX_API void tc_mesh_registry_remove_destroy_hook(tc_mesh_destroy_hook_fn cb, void* user_data);

// Same subscription rules. Fires only after the last publication sharing
// the arrays is released. The version is the one from tc_mesh_buffer_version.
TGFX_API bool tc_mesh_registry_add_buffer_destroy_hook(tc_mesh_destroy_hook_fn cb, void* user_data);
TGFX_API void tc_mesh_registry_remove_buffer_destroy_hook(tc_mesh_destroy_hook_fn cb, void* user_data);

// ============================================================================
// Mesh data helpers
// ============================================================================

// Transactional owned mesh payload. Storage is allocated and released by
// termin-mesh so callers from another shared library never transfer memory
// allocated by a different module/CRT. Callers may write through the exposed
// pointers, then either commit the complete payload or discard it.
typedef struct tc_mesh_data_builder {
    void* vertices;
    size_t vertex_count;
    uint32_t* indices;
    size_t index_count;
    tc_submesh* submeshes;
    size_t submesh_count;
    tc_vertex_layout layout;
    uint8_t draw_mode;
    // Allocation bounds owned by termin-mesh. Callers must not modify them.
    size_t vertex_capacity_bytes;
    size_t index_capacity;
    size_t submesh_capacity;
    // Optional editable targets. Preserve the allocated dimensions.
    size_t morph_target_count;
    tc_vec3f* morph_positions;
    tc_vec3f* morph_normals;
    float* morph_weights;
    // Allocation bounds for target-major arrays, owned by termin-mesh.
    size_t morph_target_capacity;
    size_t morph_vertex_count;
} tc_mesh_data_builder;

// Fill a private, initially empty builder. The registry owns its buffers on
// both outcomes and publishes against the generation and version in context.
typedef struct tc_mesh_load_provider {
    bool (*prepare)(const tc_resource_load_context*, tc_mesh_data_builder*, void* user);
    bool (*submit)(tc_resource_load_job*, void* user); // optional, for frame requests
    void (*release_user)(void* user);
    void* user;
} tc_mesh_load_provider;

// Remove with tc_resource_load_unregister. Stop and join executors before registry teardown.
TGFX_API uint64_t tc_mesh_register_loader(tc_mesh_load_provider provider);
TGFX_API tc_resource_load_result tc_mesh_request_load(tc_mesh_handle h, tc_resource_load_mode mode,
                                                      const tc_resource_load_context* parent,
                                                      tc_resource_load_ticket** pending);
TGFX_API tc_resource_load_result tc_mesh_enqueue_load(tc_mesh_handle h, tc_resource_load_ticket** pending);
// Same ownership as tc_mesh_read. A cold read only queues preparation and
// returns NULL until publication. Never executes a synchronous provider.
TGFX_API const tc_mesh* tc_mesh_read_for_frame(tc_mesh_handle h);

TGFX_API bool tc_mesh_data_builder_allocate(tc_mesh_data_builder* builder,
                                            size_t vertex_count,
                                            const tc_vertex_layout* layout,
                                            size_t index_count,
                                            size_t submesh_count);
// After allocate, optionally add zero-filled POSITION/NORMAL deltas and
// default weights. The resulting dimensions are fixed for this builder.
TGFX_API bool tc_mesh_data_builder_allocate_morphs(tc_mesh_data_builder* builder, size_t count);
TGFX_API void tc_mesh_data_builder_discard(tc_mesh_data_builder* builder);
// Capture expected_version before building. Success consumes buffers,
// failure leaves them in the builder for discard.
TGFX_API bool tc_mesh_data_builder_commit(tc_mesh_handle h,
                                          uint32_t expected_version,
                                          tc_mesh_data_builder* builder,
                                          const char* name);
typedef struct tc_mesh_publication {
    tc_mesh_handle handle;
    uint32_t expected_version;
    tc_mesh_data_builder* builder;
    const char* name;
} tc_mesh_publication;

// Each target and owned builder must be unique. Commits all versions together
// or leaves every buffer with its builder for discard by the caller.
TGFX_API bool tc_mesh_data_builder_commit_batch(const tc_mesh_publication* items, size_t count);
TGFX_API bool tc_mesh_set_data(tc_mesh_handle h,
                               const void* vertices,
                               size_t vertex_count,
                               const tc_vertex_layout* layout,
                               const uint32_t* indices,
                               size_t index_count,
                               const char* name);
// Metadata edits share vertex/index storage. Equivalent normalized sections
// are a no-op. An empty list restores the default section for an indexed mesh.
TGFX_API bool tc_mesh_set_submeshes(tc_mesh_handle h, const tc_submesh* submeshes, size_t submesh_count);
TGFX_API bool tc_mesh_set_draw_mode(tc_mesh_handle h, tc_draw_mode mode);
TGFX_API bool tc_mesh_replace_content(tc_mesh_handle h, uint32_t expected_version, const tc_mesh* source);
TGFX_API size_t tc_mesh_get_submesh_count(const tc_mesh* mesh);
TGFX_API const tc_submesh* tc_mesh_get_submesh(const tc_mesh* mesh, size_t index);

#ifdef __cplusplus
}
#endif

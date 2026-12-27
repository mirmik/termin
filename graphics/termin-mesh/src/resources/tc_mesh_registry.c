#include "mesh_internal.h"
#include <geom/tc_vec3f.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>
#include <tcbase/tc_registry_utils.h>
#include <tcbase/tc_resource_store.h>

// Bootstrap/shutdown are process operations, serialized against registry use.
// The bootstrap mutex also handles simultaneous first declarations.
static _Atomic(tc_resource_store*) store;
static tc_pool_generation_epoch epoch;
static mesh_mutex bootstrap_mutex = MESH_MUTEX_INITIALIZER;
static uint64_t next_uuid = 1;
static uint64_t loader_token;

// No references to previous publications. Metadata-only edits share the
// buffers directly, so an arbitrary run of edits has bounded release depth.
typedef struct mesh_buffers {
    _Atomic uint32_t refs;
    uint32_t version;
    void* vertices;
    uint32_t* indices;
    tc_vec3f* morph_positions;
    tc_vec3f* morph_normals;
    float* morph_weights;
} mesh_buffers;

typedef struct mesh_version {
    tc_mesh data;
    mesh_buffers* buffers;
    char name[];
} mesh_version;

// Subscriptions have stable slots. A callback runs without either lock and
// may release other versions. Unsubscribe waits only for its own callbacks.
typedef struct mesh_hook {
    tc_mesh_destroy_hook_fn callback;
    void* user;
    unsigned active;
    bool removing;
} mesh_hook;

static mesh_mutex hook_mutex = MESH_MUTEX_INITIALIZER;
static mesh_hook version_hooks[TC_MAX_MESH_DESTROY_HOOKS];
static mesh_hook buffer_hooks[TC_MAX_MESH_DESTROY_HOOKS];
#ifdef _WIN32
static CONDITION_VARIABLE hook_idle = CONDITION_VARIABLE_INIT;
#else
static pthread_cond_t hook_idle = PTHREAD_COND_INITIALIZER;
#endif

static bool add_hook(mesh_hook* hooks, tc_mesh_destroy_hook_fn cb, void* user) {
    if (!cb)
        return false;
    mesh_lock(&hook_mutex);
    for (size_t i = 0; i < TC_MAX_MESH_DESTROY_HOOKS; ++i) {
        if (!hooks[i].callback) {
            hooks[i] = (mesh_hook){.callback = cb, .user = user};
            mesh_unlock(&hook_mutex);
            return true;
        }
    }
    mesh_unlock(&hook_mutex);
    tc_log_error("tc_mesh_registry: destroy-hook table full");
    return false;
}

static void remove_hook(mesh_hook* hooks, tc_mesh_destroy_hook_fn cb, void* user) {
    mesh_lock(&hook_mutex);
    for (size_t i = 0; i < TC_MAX_MESH_DESTROY_HOOKS; ++i) {
        mesh_hook* hook = &hooks[i];
        if (hook->callback != cb || hook->user != user || hook->removing)
            continue;
        hook->removing = true;
        while (hook->active) {
#ifdef _WIN32
            SleepConditionVariableSRW(&hook_idle, &hook_mutex, INFINITE, 0);
#else
            pthread_cond_wait(&hook_idle, &hook_mutex);
#endif
        }
        *hook = (mesh_hook){0};
        break;
    }
    mesh_unlock(&hook_mutex);
}

bool tc_mesh_registry_add_destroy_hook(tc_mesh_destroy_hook_fn cb, void* user) {
    return add_hook(version_hooks, cb, user);
}

void tc_mesh_registry_remove_destroy_hook(tc_mesh_destroy_hook_fn cb, void* user) {
    remove_hook(version_hooks, cb, user);
}

bool tc_mesh_registry_add_buffer_destroy_hook(tc_mesh_destroy_hook_fn cb, void* user) {
    return add_hook(buffer_hooks, cb, user);
}

void tc_mesh_registry_remove_buffer_destroy_hook(tc_mesh_destroy_hook_fn cb, void* user) {
    remove_hook(buffer_hooks, cb, user);
}

static void notify_hooks(mesh_hook* hooks, tc_mesh_handle handle, uint32_t version) {
    mesh_lock(&hook_mutex);
    for (size_t i = 0; i < TC_MAX_MESH_DESTROY_HOOKS; ++i) {
        mesh_hook* hook = &hooks[i];
        if (!hook->callback || hook->removing)
            continue;
        ++hook->active;
        mesh_unlock(&hook_mutex);
        hook->callback(handle, version, hook->user);
        mesh_lock(&hook_mutex);
        if (!--hook->active && hook->removing) {
#ifdef _WIN32
            WakeAllConditionVariable(&hook_idle);
#else
            pthread_cond_broadcast(&hook_idle);
#endif
        }
    }
    mesh_unlock(&hook_mutex);
}

static bool retain_shared(_Atomic uint32_t* refs) {
    uint32_t count = atomic_load_explicit(refs, memory_order_relaxed);
    while (count && count < UINT32_MAX) {
        if (atomic_compare_exchange_weak_explicit(refs, &count, count + 1, memory_order_relaxed, memory_order_relaxed))
            return true;
    }
    tc_log_error("tc_mesh: invalid shared reference count");
    return false;
}

static tc_mesh_query_cache* make_cache(void) {
    tc_mesh_query_cache* cache = calloc(1, sizeof(*cache));
    if (!cache || !mesh_mutex_init(&cache->mutex)) {
        free(cache);
        tc_log_error("tc_mesh: query cache allocation failed");
        return NULL;
    }
    atomic_init(&cache->refs, 1);
    return cache;
}

static void release_cache(tc_mesh_query_cache* cache) {
    if (cache && atomic_fetch_sub_explicit(&cache->refs, 1, memory_order_acq_rel) == 1) {
        tc_mesh_free_bounds_entries(cache);
        free(cache->ray_blocks);
        mesh_mutex_destroy(&cache->mutex);
        free(cache);
    }
}

static void dispose_mesh(void* payload) {
    mesh_version* version = payload;
    const tc_mesh* mesh = &version->data;
    mesh_buffers* buffers = version->buffers;
    // A rejected edit has no snapshot and may share its proposed key with
    // a winning writer. Only published versions can enqueue retirements.
    if (mesh->_snapshot)
        notify_hooks(version_hooks, mesh->handle, mesh->header.version);
    if (buffers && atomic_fetch_sub_explicit(&buffers->refs, 1, memory_order_acq_rel) == 1) {
        if (mesh->_snapshot)
            notify_hooks(buffer_hooks, mesh->handle, buffers->version);
        free(buffers->vertices);
        free(buffers->indices);
        free(buffers->morph_positions);
        free(buffers->morph_normals);
        free(buffers->morph_weights);
        free(buffers);
    }
    free((void*)mesh->submeshes);
    release_cache(mesh->_cache);
    free(version);
}

void tc_mesh_init(void) {
    mesh_lock(&bootstrap_mutex);
    // An unregister callback must not initialize a new pool before close
    // has advanced the generation epoch of the detached one.
    if (!store && loader_token) {
        mesh_unlock(&bootstrap_mutex);
        tc_log_error("tc_mesh_init: loader teardown in progress");
        return;
    }
    if (!store)
        store = tc_resource_store_create(&epoch, dispose_mesh);
    mesh_unlock(&bootstrap_mutex);
}

void tc_mesh_shutdown(void) {
    tc_resource_store* closing = atomic_exchange(&store, NULL);
    if (!closing)
        return;
    if (loader_token)
        tc_resource_load_unregister(loader_token);
    loader_token = 0;
    tc_resource_store_close(closing);
}

tc_mesh_handle tc_mesh_create(const char* uuid) {
    tc_mesh_init();
    if (!store)
        return TC_HANDLE_INVALID;
    char generated[TC_UUID_SIZE];
    if (!uuid || !*uuid) {
        do {
            mesh_lock(&bootstrap_mutex);
            tc_generate_prefixed_uuid(generated, sizeof(generated), "mesh", &next_uuid);
            mesh_unlock(&bootstrap_mutex);
        } while (tc_mesh_contains(generated));
        uuid = generated;
    }
    return tc_resource_store_declare_named(store, uuid, NULL, true);
}

tc_mesh_handle tc_mesh_declare(const char* uuid, const char* name) {
    tc_mesh_init();
    return store ? tc_resource_store_declare_named(store, uuid, name, false) : TC_HANDLE_INVALID;
}

tc_mesh_handle tc_mesh_get_or_create(const char* uuid) {
    return tc_mesh_declare(uuid, NULL);
}

tc_mesh_handle tc_mesh_find(const char* uuid) {
    return store ? tc_resource_store_find(store, uuid) : TC_HANDLE_INVALID;
}

tc_mesh_handle tc_mesh_find_by_name(const char* name) {
    return store ? tc_resource_store_find_name(store, name) : TC_HANDLE_INVALID;
}

bool tc_mesh_register_uuid_alias(const char* uuid, tc_mesh_handle target) {
    return store && tc_resource_store_alias(store, target, uuid);
}

bool tc_mesh_acquire(tc_mesh_handle h) {
    return store && tc_resource_store_acquire(store, h);
}

bool tc_mesh_release(tc_mesh_handle h) {
    return store && tc_resource_store_release(store, h);
}

bool tc_mesh_destroy(tc_mesh_handle h) {
    if (tc_mesh_is_valid(h))
        tc_log_error("tc_mesh_destroy: (%u,%u) has live owners, use tc_mesh_release", h.index, h.generation);
    return false;
}

bool tc_mesh_unpublish(tc_mesh_handle h) {
    return store && tc_resource_store_unpublish(store, h);
}

bool tc_mesh_is_valid(tc_mesh_handle h) {
    return store && tc_resource_store_info(store, h, NULL);
}

bool tc_mesh_contains(const char* uuid) {
    return !tc_handle_is_invalid(tc_mesh_find(uuid));
}

size_t tc_mesh_count(void) {
    return store ? tc_resource_store_count(store) : 0;
}

uint32_t tc_mesh_version(tc_mesh_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) ? (uint32_t)info.version : 0;
}

bool tc_mesh_is_loaded(tc_mesh_handle h) {
    return tc_mesh_version(h) != 0;
}

const tc_mesh* tc_mesh_read(tc_mesh_handle h) {
    if (tc_mesh_handle_is_invalid(h))
        return NULL;
    const tc_resource_snapshot* held = NULL;
    if (!store || !tc_resource_store_read_info(store, h, NULL, &held)) {
        tc_log_error("stale resource handle dereference: type=tc_mesh index=%u generation=%u", h.index, h.generation);
        return NULL;
    }
    return tc_resource_snapshot_data(held);
}

uint32_t tc_mesh_buffer_version(const tc_mesh* mesh) {
    if (!mesh || tc_resource_snapshot_data(mesh->_snapshot) != mesh)
        return 0;
    return ((const mesh_version*)mesh)->buffers->version;
}

const tc_mesh* tc_mesh_read_retain(const tc_mesh* mesh) {
    return mesh && tc_resource_snapshot_data(mesh->_snapshot) == mesh && tc_resource_snapshot_retain(mesh->_snapshot)
               ? mesh
               : NULL;
}

void tc_mesh_read_release(const tc_mesh* mesh) {
    if (mesh)
        tc_resource_snapshot_release(mesh->_snapshot);
}

static void discard_geometry(void* candidate, void* user) {
    (void)user;
    tc_mesh_data_builder_discard(candidate);
    free(candidate);
}

static void* prepare_geometry(const tc_resource_load_context* context, void* user) {
    tc_mesh_load_provider* provider = user;
    tc_mesh_data_builder* builder = calloc(1, sizeof(*builder));
    if (!builder)
        return NULL;
    if (!provider->prepare(context, builder, provider->user) || !builder->vertices || !builder->vertex_count) {
        discard_geometry(builder, NULL);
        return NULL;
    }
    return builder;
}

static bool commit_geometry(const tc_resource_load_context* context, void* candidate, void* user) {
    (void)user;
    if (context->store != store || context->expected_version >= UINT32_MAX ||
        !tc_mesh_data_builder_commit(context->handle, (uint32_t)context->expected_version, candidate, NULL))
        return false;
    free(candidate);
    return true;
}

static bool submit_geometry(tc_resource_load_job* job, void* user) {
    tc_mesh_load_provider* provider = user;
    return provider->submit(job, provider->user);
}

static void release_loader(void* user) {
    tc_mesh_load_provider* provider = user;
    if (provider->release_user)
        provider->release_user(provider->user);
    free(provider);
}

uint64_t tc_mesh_register_loader(tc_mesh_load_provider provider) {
    if (!provider.prepare)
        return 0;
    tc_mesh_init();
    tc_mesh_load_provider* owned = malloc(sizeof(*owned));
    if (!owned)
        return 0;
    *owned = provider;
    uint64_t token = tc_resource_load_register(store, (tc_resource_load_provider){
        .prepare = prepare_geometry, .discard = discard_geometry, .commit = commit_geometry,
        .submit = provider.submit ? submit_geometry : NULL, .release_user = release_loader, .user = owned});
    if (token)
        loader_token = token;
    else
        free(owned);
    return token;
}

tc_resource_load_result tc_mesh_request_load(tc_mesh_handle h, tc_resource_load_mode mode,
                                             const tc_resource_load_context* parent,
                                             tc_resource_load_ticket** pending) {
    return tc_resource_load_request(store, h, mode, parent, pending);
}

tc_resource_load_result tc_mesh_enqueue_load(tc_mesh_handle h, tc_resource_load_ticket** pending) {
    return tc_resource_load_enqueue(store, h, pending);
}

const tc_mesh* tc_mesh_read_for_frame(tc_mesh_handle h) {
    const tc_mesh* mesh = tc_mesh_read(h);
    if (mesh || !store || tc_mesh_handle_is_invalid(h))
        return mesh;
    return tc_resource_load_enqueue_observed(store, h) == TC_LOAD_LOADED ? tc_mesh_read(h) : NULL;
}

const tc_mesh* tc_mesh_read_loaded(tc_mesh_handle h) {
    const tc_mesh* mesh = tc_mesh_read(h);
    if (mesh || !store || tc_mesh_handle_is_invalid(h))
        return mesh;
    return tc_mesh_request_load(h, TC_LOAD_ENSURE, NULL, NULL) == TC_LOAD_LOADED ? tc_mesh_read(h) : NULL;
}

bool tc_mesh_ensure_loaded(tc_mesh_handle h) {
    const tc_mesh* mesh = tc_mesh_read_loaded(h);
    bool ready = mesh != NULL;
    tc_mesh_read_release(mesh);
    return ready;
}

bool tc_mesh_raycast_handle(tc_mesh_handle h, const tc_mesh_ray* ray, tc_mesh_hit* out_hit) {
    const tc_mesh* mesh = tc_mesh_read_loaded(h);
    bool success = mesh && tc_mesh_raycast(mesh, ray, out_hit);
    tc_mesh_read_release(mesh);
    return success;
}

bool tc_mesh_find_surface_edge_query_handle(tc_mesh_handle h,
                                            const tc_mesh_surface_edge_query* query,
                                            tc_mesh_surface_edge_hit* out_hit) {
    const tc_mesh* mesh = tc_mesh_read_loaded(h);
    bool success = mesh && tc_mesh_find_surface_edge_query(mesh, query, out_hit);
    tc_mesh_read_release(mesh);
    return success;
}

bool tc_mesh_find_nearest_surface_edge_metric_handle(
    tc_mesh_handle h, tc_vec3f point, tc_vec3f up, tc_vec3f metric, tc_mesh_surface_edge_hit* out_hit) {
    const tc_mesh* mesh = tc_mesh_read_loaded(h);
    bool success = mesh && tc_mesh_find_nearest_surface_edge_metric(mesh, point, up, metric, out_hit);
    tc_mesh_read_release(mesh);
    return success;
}

bool tc_mesh_get_info(tc_mesh_handle h, tc_mesh_info* out) {
    tc_resource_record_info info;
    const tc_resource_snapshot* held;
    if (!out || !store || !tc_resource_store_read_info(store, h, &info, &held))
        return false;
    *out = (tc_mesh_info){.handle = h, .name = info.name, .ref_count = info.owners};
    memcpy(out->uuid, info.uuid, sizeof(out->uuid));
    const tc_mesh* mesh = tc_resource_snapshot_data(held);
    if (mesh) {
        out->version = mesh->header.version;
        out->is_loaded = 1;
        out->vertex_count = mesh->vertex_count;
        out->index_count = mesh->index_count;
        out->stride = mesh->layout.stride;
        out->memory_bytes =
            tc_mesh_vertices_size(mesh) + tc_mesh_indices_size(mesh) + mesh->submesh_count * sizeof(tc_submesh) +
            mesh->morph_target_count * (2 * mesh->vertex_count * sizeof(tc_vec3f) + sizeof(float));
        tc_mesh_read_release(mesh);
    }
    return true;
}

void tc_mesh_free_all_info(tc_mesh_info* infos) {
    free(infos);
}

tc_mesh_info* tc_mesh_get_all_info(size_t* count) {
    if (!count)
        return NULL;
    *count = 0;
    if (!store)
        return NULL;
    size_t n;
    tc_handle* handles = tc_resource_store_handles(store, &n);
    if (!handles)
        return NULL;
    tc_mesh_info* infos = calloc(n, sizeof(*infos));
    if (infos) {
        for (size_t i = 0; i < n; ++i) {
            if (tc_mesh_get_info(handles[i], &infos[*count]))
                ++*count;
        }
    } else {
        tc_log_error("tc_mesh_get_all_info: allocation failed");
    }
    tc_resource_store_free_handles(handles);
    return infos;
}

static bool tc_mesh_checked_size_mul(size_t count, size_t element_size, size_t* out, const char* context) {
    if (!out)
        return false;
    if (element_size != 0 && count > SIZE_MAX / element_size) {
        tc_log(TC_LOG_ERROR, "%s: size overflow: count=%zu element_size=%zu", context, count, element_size);
        return false;
    }
    *out = count * element_size;
    return true;
}

static bool tc_mesh_validate_submesh_range_for_count(
    size_t index_count, const char* mesh_name, const tc_submesh* submesh, size_t submesh_index, const char* context) {
    if (!submesh)
        return false;
    if (submesh->index_count == 0) {
        tc_log(TC_LOG_ERROR,
               "%s: submesh %zu has zero index_count for mesh '%s'",
               context,
               submesh_index,
               mesh_name ? mesh_name : "");
        return false;
    }
    if ((size_t)submesh->first_index > index_count ||
        (size_t)submesh->index_count > index_count - (size_t)submesh->first_index) {
        const size_t range_end = (size_t)submesh->first_index + (size_t)submesh->index_count;
        tc_log(TC_LOG_ERROR,
               "%s: submesh %zu range [%u, %zu) exceeds mesh '%s' index_count=%zu",
               context,
               submesh_index,
               submesh->first_index,
               range_end,
               mesh_name ? mesh_name : "",
               index_count);
        return false;
    }
    return true;
}

void tc_mesh_data_builder_discard(tc_mesh_data_builder* builder) {
    if (!builder)
        return;
    free(builder->vertices);
    free(builder->indices);
    free(builder->submeshes);
    free(builder->morph_positions);
    free(builder->morph_normals);
    free(builder->morph_weights);
    memset(builder, 0, sizeof(*builder));
}

bool tc_mesh_data_builder_allocate(tc_mesh_data_builder* builder,
                                   size_t vertex_count,
                                   const tc_vertex_layout* layout,
                                   size_t index_count,
                                   size_t submesh_count) {
    if (!builder || !layout) {
        tc_log(TC_LOG_ERROR, "tc_mesh_data_builder_allocate: builder and layout are required");
        return false;
    }

    memset(builder, 0, sizeof(*builder));

    if (vertex_count > 0 && layout->stride == 0) {
        tc_log(TC_LOG_ERROR, "tc_mesh_data_builder_allocate: non-empty vertex payload has zero stride");
        return false;
    }
    if (index_count > UINT32_MAX) {
        tc_log(
            TC_LOG_ERROR, "tc_mesh_data_builder_allocate: index_count=%zu exceeds uint32 submesh range", index_count);
        return false;
    }

    size_t vertex_size = 0;
    size_t index_size = 0;
    size_t effective_submesh_count = submesh_count;
    if (effective_submesh_count == 0 && index_count > 0)
        effective_submesh_count = 1;
    size_t submesh_size = 0;
    if (!tc_mesh_checked_size_mul(
            vertex_count, layout->stride, &vertex_size, "tc_mesh_data_builder_allocate(vertices)") ||
        !tc_mesh_checked_size_mul(
            index_count, sizeof(uint32_t), &index_size, "tc_mesh_data_builder_allocate(indices)") ||
        !tc_mesh_checked_size_mul(
            effective_submesh_count, sizeof(tc_submesh), &submesh_size, "tc_mesh_data_builder_allocate(submeshes)")) {
        return false;
    }

    void* vertices = vertex_count ? calloc(1, vertex_size) : NULL;
    if (vertex_count && !vertices) {
        tc_log(TC_LOG_ERROR, "tc_mesh_data_builder_allocate: vertex allocation failed (%zu bytes)", vertex_size);
        return false;
    }
    uint32_t* indices = index_count ? (uint32_t*)calloc(1, index_size) : NULL;
    if (index_count && !indices) {
        tc_log(TC_LOG_ERROR, "tc_mesh_data_builder_allocate: index allocation failed (%zu bytes)", index_size);
        free(vertices);
        return false;
    }
    tc_submesh* submeshes = effective_submesh_count ? (tc_submesh*)calloc(1, submesh_size) : NULL;
    if (effective_submesh_count && !submeshes) {
        tc_log(TC_LOG_ERROR, "tc_mesh_data_builder_allocate: submesh allocation failed (%zu bytes)", submesh_size);
        free(indices);
        free(vertices);
        return false;
    }

    builder->vertices = vertices;
    builder->vertex_count = vertex_count;
    builder->indices = indices;
    builder->index_count = index_count;
    builder->submeshes = submeshes;
    builder->submesh_count = effective_submesh_count;
    builder->layout = *layout;
    builder->vertex_capacity_bytes = vertex_size;
    builder->index_capacity = index_count;
    builder->submesh_capacity = effective_submesh_count;

    if (submesh_count == 0 && index_count > 0) {
        builder->submeshes[0].first_index = 0;
        builder->submeshes[0].index_count = (uint32_t)index_count;
        builder->submeshes[0].draw_mode = TC_DRAW_TRIANGLES;
    }
    return true;
}

bool tc_mesh_data_builder_allocate_morphs(tc_mesh_data_builder* builder, size_t count) {
    if (!builder || !builder->vertices || !builder->vertex_count || !count || builder->morph_target_capacity) {
        tc_log_error("tc_mesh_data_builder_allocate_morphs: expected vertices and a new nonempty target set");
        return false;
    }
    size_t deltas, bytes;
    if (!tc_mesh_checked_size_mul(count, builder->vertex_count, &deltas, "tc_mesh: morph delta count") ||
        !tc_mesh_checked_size_mul(deltas, sizeof(tc_vec3f), &bytes, "tc_mesh: morph delta size"))
        return false;
    tc_vec3f* positions = calloc(1, bytes);
    tc_vec3f* normals = calloc(1, bytes);
    float* weights = calloc(count, sizeof(float));
    if (!positions || !normals || !weights) {
        tc_log_error("tc_mesh: allocation failed for %zu morph targets with %zu vertices", count, builder->vertex_count);
        free(positions);
        free(normals);
        free(weights);
        return false;
    }
    builder->morph_target_count = builder->morph_target_capacity = count;
    builder->morph_vertex_count = builder->vertex_count;
    builder->morph_positions = positions;
    builder->morph_normals = normals;
    builder->morph_weights = weights;
    return true;
}

static bool validate_morphs(const tc_mesh_data_builder* builder) {
    const size_t count = builder->morph_target_count;
    if (count != builder->morph_target_capacity ||
        (count && (builder->morph_vertex_count != builder->vertex_count || !builder->morph_positions ||
                   !builder->morph_normals || !builder->morph_weights))) {
        tc_log_error("tc_mesh_data_builder_commit: incomplete morph storage or changed morph dimensions");
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!isfinite(builder->morph_weights[i])) {
            tc_log_error("tc_mesh_data_builder_commit: nonfinite morph weight at target %zu", i);
            return false;
        }
    }
    for (size_t i = 0; i < count * builder->vertex_count; ++i) {
        if (!tc_vec3f_is_finite(builder->morph_positions[i]) || !tc_vec3f_is_finite(builder->morph_normals[i])) {
            tc_log_error("tc_mesh_data_builder_commit: nonfinite morph delta at element %zu", i);
            return false;
        }
    }
    return true;
}

static void normalize_section(tc_submesh* section, const char* default_name) {
    section->name[TC_SUBMESH_NAME_MAX - 1] = '\0';
    if (section->draw_mode != TC_DRAW_LINES)
        section->draw_mode = TC_DRAW_TRIANGLES;
    if (!section->name[0])
        snprintf(section->name, sizeof(section->name), "%s", default_name);
}

static mesh_version*
make_version(tc_mesh_handle h, const tc_resource_record_info* info, const char* label, uint32_t expected) {
    if (expected == UINT32_MAX) {
        tc_log_error("tc_mesh: version exhausted for (%u,%u)", h.index, h.generation);
        return NULL;
    }
    const size_t length = label ? strlen(label) + 1 : 0;
    mesh_version* version = calloc(1, sizeof(*version) + length);
    if (!version) {
        tc_log_error("tc_mesh: version allocation failed");
        return NULL;
    }
    tc_mesh* mesh = &version->data;
    mesh->handle = h;
    mesh->header.version = expected + 1;
    mesh->header.is_loaded = 1;
    memcpy(mesh->header.uuid, info->uuid, sizeof(info->uuid));
    if (label)
        mesh->header.name = memcpy(version->name, label, length);
    return version;
}

static bool prepare_publication(const tc_mesh_publication* item, tc_resource_publication* out) {
    const tc_mesh_handle h = item->handle;
    const uint32_t expected_version = item->expected_version;
    tc_mesh_data_builder* builder = item->builder;
    const char* name = item->name;
    tc_resource_record_info info;
    if (!store || !builder || !tc_resource_store_info(store, h, &info)) {
        tc_log(TC_LOG_ERROR, "tc_mesh_data_builder_commit: mesh and builder are required");
        return false;
    }
    if ((builder->vertex_count > 0 && (!builder->vertices || builder->layout.stride == 0)) ||
        (builder->index_count > 0 && !builder->indices) || (builder->submesh_count > 0 && !builder->submeshes)) {
        tc_log(TC_LOG_ERROR, "tc_mesh_data_builder_commit: builder storage is incomplete");
        return false;
    }
    size_t vertex_size = 0;
    if (!tc_mesh_checked_size_mul(
            builder->vertex_count, builder->layout.stride, &vertex_size, "tc_mesh_data_builder_commit(vertices)")) {
        return false;
    }
    if (vertex_size > builder->vertex_capacity_bytes || builder->index_count > builder->index_capacity ||
        builder->submesh_count > builder->submesh_capacity) {
        tc_log(TC_LOG_ERROR,
               "tc_mesh_data_builder_commit: payload exceeds allocation "
               "(vertices=%zu/%zu indices=%zu/%zu submeshes=%zu/%zu)",
               vertex_size,
               builder->vertex_capacity_bytes,
               builder->index_count,
               builder->index_capacity,
               builder->submesh_count,
               builder->submesh_capacity);
        return false;
    }
    if (builder->index_count > UINT32_MAX) {
        tc_log(TC_LOG_ERROR,
               "tc_mesh_data_builder_commit: index_count=%zu exceeds uint32 submesh range",
               builder->index_count);
        return false;
    }
    if (builder->index_count > 0 && builder->submesh_count == 0) {
        tc_log(TC_LOG_ERROR, "tc_mesh_data_builder_commit: indexed mesh has no submeshes");
        return false;
    }

    if (!validate_morphs(builder))
        return false;
    const char* effective_name = name ? name : (info.name ? info.name : info.uuid);
    for (size_t i = 0; i < builder->submesh_count; ++i) {
        if (!tc_mesh_validate_submesh_range_for_count(
                builder->index_count, effective_name, &builder->submeshes[i], i, "tc_mesh_data_builder_commit")) {
            return false;
        }
    }

    for (size_t i = 0; i < builder->submesh_count; ++i)
        normalize_section(&builder->submeshes[i], effective_name);

    if (builder->layout.attrib_count > TC_VERTEX_ATTRIBS_MAX) {
        tc_log_error("tc_mesh_data_builder_commit: too many vertex attributes");
        return false;
    }
    for (size_t i = 0; i < builder->layout.attrib_count; ++i)
        builder->layout.attribs[i].name[TC_ATTRIB_NAME_MAX - 1] = '\0';
    mesh_version* version = make_version(h, &info, name ? name : info.name, expected_version);
    if (!version)
        return false;
    tc_mesh* mesh = &version->data;
    mesh->_cache = make_cache();
    version->buffers = malloc(sizeof(*version->buffers));
    if (!mesh->_cache || !version->buffers) {
        tc_log_error("tc_mesh_data_builder_commit: allocation failed");
        release_cache(mesh->_cache);
        free(version->buffers);
        free(version);
        return false;
    }
    atomic_init(&version->buffers->refs, 1);
    version->buffers->version = mesh->header.version;
    version->buffers->vertices = builder->vertices;
    version->buffers->indices = builder->indices;
    version->buffers->morph_positions = builder->morph_positions;
    version->buffers->morph_normals = builder->morph_normals;
    version->buffers->morph_weights = builder->morph_weights;
    mesh->morph_target_count = builder->morph_target_count;
    mesh->morph_positions = builder->morph_positions;
    mesh->morph_normals = builder->morph_normals;
    mesh->morph_weights = builder->morph_weights;
    mesh->vertices = builder->vertices;
    mesh->vertex_count = builder->vertex_count;
    mesh->indices = builder->indices;
    mesh->index_count = builder->index_count;
    mesh->submeshes = builder->submeshes;
    mesh->submesh_count = builder->submesh_count;
    mesh->layout = builder->layout;
    mesh->draw_mode = builder->draw_mode;
    *out = (tc_resource_publication){store, h, expected_version, version, name, &mesh->_snapshot, NULL};
    return true;
}

static int builder_order(const void* lhs, const void* rhs) {
    uintptr_t a = (uintptr_t)*(tc_mesh_data_builder* const*)lhs;
    uintptr_t b = (uintptr_t)*(tc_mesh_data_builder* const*)rhs;
    return (a > b) - (a < b);
}

bool tc_mesh_data_builder_commit_batch(const tc_mesh_publication* items, size_t count) {
    if (!items || count == 0) {
        tc_log_error("tc_mesh_data_builder_commit_batch: missing publications");
        return false;
    }
    // The store checks duplicate handles, but two distinct handles must
    // never take ownership of the same builder's buffers either.
    if (count > 1) {
        tc_mesh_data_builder** builders = calloc(count, sizeof(*builders));
        if (!builders) {
            tc_log_error("tc_mesh_data_builder_commit_batch: builder list allocation failed");
            return false;
        }
        for (size_t i = 0; i < count; ++i)
            builders[i] = items[i].builder;
        qsort(builders, count, sizeof(*builders), builder_order);
        for (size_t i = 1; i < count; ++i) {
            if (builders[i - 1] == builders[i]) {
                free(builders);
                tc_log_error("tc_mesh_data_builder_commit_batch: duplicate builder");
                return false;
            }
        }
        free(builders);
    }
    tc_resource_publication single;
    tc_resource_publication* batch = count == 1 ? &single : calloc(count, sizeof(*batch));
    if (!batch) {
        tc_log_error("tc_mesh_data_builder_commit_batch: allocation failed");
        return false;
    }
    size_t prepared = 0;
    for (; prepared < count; ++prepared) {
        if (!prepare_publication(&items[prepared], &batch[prepared]))
            break;
    }
    const bool success = prepared == count && tc_resource_store_publish_batch(batch, count);
    for (size_t i = 0; i < prepared; ++i) {
        if (success) {
            memset(items[i].builder, 0, sizeof(*items[i].builder));
        } else {
            // These wrappers only borrowed the builder's arrays until commit.
            mesh_version* version = batch[i].payload;
            release_cache(version->data._cache);
            free(version->buffers);
            free(version);
        }
    }
    if (count > 1)
        free(batch);
    return success;
}

bool tc_mesh_data_builder_commit(tc_mesh_handle h,
                                 uint32_t expected_version,
                                 tc_mesh_data_builder* builder,
                                 const char* name) {
    const tc_mesh_publication item = {h, expected_version, builder, name};
    return tc_mesh_data_builder_commit_batch(&item, 1);
}

size_t tc_mesh_get_submesh_count(const tc_mesh* mesh) {
    if (!mesh)
        return 0;
    return mesh->submesh_count;
}

const tc_submesh* tc_mesh_get_submesh(const tc_mesh* mesh, size_t index) {
    if (!mesh || index >= mesh->submesh_count)
        return NULL;
    return &mesh->submeshes[index];
}

bool tc_mesh_set_data(tc_mesh_handle h,
                      const void* vertices,
                      size_t vertex_count,
                      const tc_vertex_layout* layout,
                      const uint32_t* indices,
                      size_t index_count,
                      const char* name) {
    const uint32_t expected = tc_mesh_version(h);
    if (!layout) {
        tc_log(TC_LOG_ERROR, "tc_mesh_set_data: mesh and layout are required");
        return false;
    }

    tc_mesh_data_builder builder;
    if (!tc_mesh_data_builder_allocate(&builder, vertex_count, layout, index_count, 0))
        return false;
    if (vertices && vertex_count)
        memcpy(builder.vertices, vertices, builder.vertex_capacity_bytes);
    if (indices && index_count)
        memcpy(builder.indices, indices, index_count * sizeof(*indices));
    if (!tc_mesh_data_builder_commit(h, expected, &builder, name)) {
        tc_mesh_data_builder_discard(&builder);
        return false;
    }
    return true;
}

// ============================================================================

bool tc_mesh_replace_content(tc_mesh_handle h, uint32_t expected, const tc_mesh* source) {
    tc_mesh_data_builder builder;
    if (source && source->morph_target_count &&
        (!source->morph_positions || !source->morph_normals || !source->morph_weights)) {
        tc_log_error("tc_mesh_replace_content: missing morph storage");
        return false;
    }
    if (!source || (source->submesh_count && !source->submeshes) || (source->vertex_count && !source->vertices) ||
        (source->index_count && !source->indices) ||
        !tc_mesh_data_builder_allocate(
            &builder, source->vertex_count, &source->layout, source->index_count, source->submesh_count))
        return false;
    if (source->vertex_count)
        memcpy(builder.vertices, source->vertices, tc_mesh_vertices_size(source));
    if (source->index_count)
        memcpy(builder.indices, source->indices, tc_mesh_indices_size(source));
    if (source->submesh_count)
        memcpy(builder.submeshes, source->submeshes, source->submesh_count * sizeof(tc_submesh));
    else if (builder.submesh_count)
        builder.submeshes[0].draw_mode = source->draw_mode;
    builder.draw_mode = source->draw_mode;
    if (source->morph_target_count) {
        if (!tc_mesh_data_builder_allocate_morphs(&builder, source->morph_target_count)) {
            tc_mesh_data_builder_discard(&builder);
            return false;
        }
        const size_t bytes = source->morph_target_count * source->vertex_count * sizeof(tc_vec3f);
        memcpy(builder.morph_positions, source->morph_positions, bytes);
        memcpy(builder.morph_normals, source->morph_normals, bytes);
        memcpy(builder.morph_weights, source->morph_weights, source->morph_target_count * sizeof(float));
    }
    if (tc_mesh_data_builder_commit(h, expected, &builder, NULL))
        return true;
    tc_mesh_data_builder_discard(&builder);
    return false;
}

static bool same_range(const tc_submesh* a, const tc_submesh* b) {
    return a->first_index == b->first_index && a->index_count == b->index_count && a->vertex_offset == b->vertex_offset;
}

// The caller holds source until this edit is committed or completely discarded.
// A section array may itself be borrowed from that same publication.
static bool edit_sections(const tc_mesh* source, const tc_submesh* sections, size_t count, uint8_t mode) {
    tc_resource_record_info info;
    if (!tc_resource_store_info(store, source->handle, &info) || !info.published ||
        info.version != source->header.version) {
        tc_log_error("tc_mesh: stale or unpublished mesh '%s'", source->header.uuid);
        return false;
    }
    if (sections == source->submeshes && count == source->submesh_count && mode == source->draw_mode)
        return true;
    tc_submesh fallback = {.index_count = (uint32_t)source->index_count, .draw_mode = mode};
    if (!count && source->index_count) {
        sections = &fallback;
        count = 1;
    }
    if ((count && !sections) || count > SIZE_MAX / sizeof(tc_submesh)) {
        tc_log_error("tc_mesh_set_submeshes: invalid section array");
        return false;
    }

    const char* label = info.name ? info.name : info.uuid;
    bool same_ranges = count == source->submesh_count;
    bool unchanged = same_ranges && mode == source->draw_mode;
    for (size_t i = 0; i < count; ++i) {
        if (!tc_mesh_validate_submesh_range_for_count(
                source->index_count, label, &sections[i], i, "tc_mesh_set_submeshes"))
            return false;
        same_ranges = same_ranges && same_range(&sections[i], &source->submeshes[i]);
        if (unchanged) {
            tc_submesh section = sections[i];
            normalize_section(&section, label);
            const tc_submesh* old = &source->submeshes[i];
            unchanged = same_ranges && section.material_slot == old->material_slot &&
                        section.draw_mode == old->draw_mode && !strcmp(section.name, old->name);
        }
    }
    if (unchanged)
        return true;

    mesh_version* version = make_version(source->handle, &info, info.name, source->header.version);
    if (!version)
        return false;
    tc_mesh* mesh = &version->data;
    tc_submesh* copy = count ? malloc(count * sizeof(*copy)) : NULL;
    if (count && !copy) {
        tc_log_error("tc_mesh: failed to allocate draw sections");
        free(version);
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        copy[i] = sections[i];
        normalize_section(&copy[i], label);
    }
    mesh->submeshes = copy;
    mesh->submesh_count = count;
    mesh->draw_mode = mode;
    mesh->layout = source->layout;
    mesh->vertices = source->vertices;
    mesh->vertex_count = source->vertex_count;
    mesh->indices = source->indices;
    mesh->index_count = source->index_count;
    mesh->morph_target_count = source->morph_target_count;
    mesh->morph_positions = source->morph_positions;
    mesh->morph_normals = source->morph_normals;
    mesh->morph_weights = source->morph_weights;

    mesh_buffers* buffers = ((const mesh_version*)source)->buffers;
    if (!retain_shared(&buffers->refs))
        goto fail;
    version->buffers = buffers;
    if (same_ranges) {
        // Bounds and skinning depend on ranges, not topology or material slots.
        if (!retain_shared(&source->_cache->refs))
            goto fail;
        mesh->_cache = source->_cache;
    } else {
        mesh->_cache = make_cache();
        if (!mesh->_cache)
            goto fail;
    }
    if (tc_resource_store_publish_named(store, source->handle, source->header.version, version, NULL, &mesh->_snapshot))
        return true;
fail:
    dispose_mesh(version);
    return false;
}

bool tc_mesh_set_submeshes(tc_mesh_handle h, const tc_submesh* sections, size_t count) {
    const tc_mesh* mesh = tc_mesh_read(h);
    bool ok = mesh && edit_sections(mesh, sections, count, mesh->draw_mode);
    tc_mesh_read_release(mesh);
    return ok;
}

bool tc_mesh_set_draw_mode(tc_mesh_handle h, tc_draw_mode mode) {
    if (mode != TC_DRAW_TRIANGLES && mode != TC_DRAW_LINES) {
        tc_log_error("tc_mesh_set_draw_mode: invalid mode %d", (int)mode);
        return false;
    }
    const tc_mesh* mesh = tc_mesh_read_loaded(h);
    if (!mesh)
        return false;
    const tc_submesh* sections = mesh->submeshes;
    tc_submesh single;
    if (mesh->draw_mode != mode && mesh->submesh_count == 1) {
        single = sections[0];
        single.draw_mode = (uint8_t)mode;
        sections = &single;
    }
    const bool ok = edit_sections(mesh, sections, mesh->submesh_count, (uint8_t)mode);
    tc_mesh_read_release(mesh);
    return ok;
}

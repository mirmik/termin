// The registry owns identity only. All authored data is private until commit.
#include "tgfx/resources/tc_material_registry.h"
#include "tgfx/resources/tc_shader_registry.h"
#include "tgfx/resources/tc_texture_registry.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>
#include <tcbase/tc_registry_utils.h>
#include <tcbase/tc_resource_store.h>
#include <tcbase/tc_string.h>

static _Atomic(tc_resource_store*) store;
static uint64_t loader_token;
static tc_pool_generation_epoch epoch;
static uint64_t next_uuid = 1;

#ifdef _WIN32
#include <windows.h>
static SRWLOCK bootstrap = SRWLOCK_INIT;
static void enter_bootstrap(void) {
    AcquireSRWLockExclusive(&bootstrap);
}
static void leave_bootstrap(void) {
    ReleaseSRWLockExclusive(&bootstrap);
}
#else
#include <pthread.h>
static pthread_mutex_t bootstrap = PTHREAD_MUTEX_INITIALIZER;
static void enter_bootstrap(void) {
    pthread_mutex_lock(&bootstrap);
}
static void leave_bootstrap(void) {
    pthread_mutex_unlock(&bootstrap);
}
#endif

// One strong reference per distinct dependency, including inspector-only
// bindings. A render collection selects the exact shader version at submission.
// Pixel contents still require external synchronization.
typedef struct material_dependencies {
    size_t shader_count;
    size_t texture_count;
    tc_shader_handle shaders[TC_MATERIAL_MAX_PHASES];
    tc_texture_handle textures[(TC_MATERIAL_MAX_PHASES + 1) * TC_MATERIAL_MAX_TEXTURES];
} material_dependencies;

typedef struct tc_material_storage {
    tc_material data;
    char* strings;
    material_dependencies dependencies;
    tc_material_handle target;
    uint32_t expected;
    // Private edits borrow their initial dependencies from a retained
    // publication. Shaders created as part of an edit need temporary owners.
    const tc_material* base;
    tc_shader_handle added[TC_MATERIAL_MAX_PHASES];
} tc_material_storage;

static void release_dependencies(material_dependencies* refs) {
    while (refs->shader_count)
        tc_shader_release_handle(refs->shaders[--refs->shader_count]);
    while (refs->texture_count)
        tc_texture_release_handle(refs->textures[--refs->texture_count]);
}

static bool retain_texture(material_dependencies* refs, tc_texture_handle handle) {
    if (tc_texture_handle_is_invalid(handle))
        return true;
    for (size_t i = 0; i < refs->texture_count; ++i)
        if (tc_texture_handle_eq(refs->textures[i], handle))
            return true;
    if (!tc_texture_acquire(handle))
        return false;
    refs->textures[refs->texture_count++] = handle;
    return true;
}

static bool retain_shader(material_dependencies* refs, tc_shader_handle handle) {
    if (tc_shader_handle_is_invalid(handle))
        return true;
    for (size_t i = 0; i < refs->shader_count; ++i)
        if (tc_shader_handle_eq(refs->shaders[i], handle))
            return true;
    if (!tc_shader_acquire(handle))
        return false;
    refs->shaders[refs->shader_count++] = handle;
    return true;
}

static bool retain_dependencies(const tc_material* mat, material_dependencies* refs) {
    if (mat->phase_count > TC_MATERIAL_MAX_PHASES || mat->texture_handle_count > TC_MATERIAL_MAX_TEXTURES ||
        mat->texture_source_count > TC_MATERIAL_MAX_TEXTURES)
        return false;
    for (size_t i = 0; i < mat->phase_count; ++i) {
        const tc_material_phase* phase = &mat->phases[i];
        if (phase->texture_count > TC_MATERIAL_MAX_TEXTURES || phase->uniform_count > TC_MATERIAL_MAX_UNIFORMS ||
            phase->options.count > TC_MATERIAL_MAX_MARKS || !retain_shader(refs, phase->shader))
            return false;
        for (size_t j = 0; j < phase->texture_count; ++j)
            if (!retain_texture(refs, phase->textures[j].texture))
                return false;
    }
    for (size_t i = 0; i < mat->texture_handle_count; ++i)
        if (!retain_texture(refs, mat->texture_handles[i].texture))
            return false;
    return true;
}

static void dispose_material(void* payload) {
    tc_material_storage* storage = payload;
    release_dependencies(&storage->dependencies);
    free(storage->strings);
    free(storage);
}

void tc_material_init(void) {
    if (store)
        return;
    enter_bootstrap();
    // An unregister callback must not initialize a new pool before close
    // has advanced the generation epoch of the detached one.
    if (!store && loader_token) {
        leave_bootstrap();
        tc_log_error("tc_material_init: loader teardown in progress");
        return;
    }
    if (!store)
        store = tc_resource_store_create(&epoch, dispose_material);
    leave_bootstrap();
}

void tc_material_shutdown(void) {
    tc_resource_store* closing = atomic_exchange(&store, NULL);
    if (!closing)
        return;
    if (loader_token)
        tc_resource_load_unregister(loader_token);
    loader_token = 0;
    tc_resource_store_close(closing);
}

uint64_t tc_material_register_loader(tc_resource_load_provider provider) {
    if (!provider.commit) {
        tc_log_error("tc_material_register_loader: typed commit is required");
        return 0;
    }
    tc_material_init();
    const uint64_t token = tc_resource_load_register(store, provider);
    if (token)
        loader_token = token;
    return token;
}

tc_resource_load_result tc_material_request_load(tc_material_handle h, tc_resource_load_mode mode,
                                                 const tc_resource_load_context* parent,
                                                 tc_resource_load_ticket** pending) {
    return tc_resource_load_request(store, h, mode, parent, pending);
}

tc_resource_load_result tc_material_enqueue_load(tc_material_handle h, tc_resource_load_ticket** pending) {
    return tc_resource_load_enqueue(store, h, pending);
}

tc_material_handle tc_material_find(const char* uuid) {
    return store ? tc_resource_store_find(store, uuid) : TC_HANDLE_INVALID;
}

tc_material_handle tc_material_find_by_name(const char* name) {
    return store ? tc_resource_store_find_name(store, name) : TC_HANDLE_INVALID;
}

tc_material_handle tc_material_declare(const char* uuid, const char* name) {
    tc_material_init();
    return store ? tc_resource_store_declare_named(store, uuid, name, false) : TC_HANDLE_INVALID;
}

bool tc_material_acquire(tc_material_handle h) {
    return store && tc_resource_store_acquire(store, h);
}

bool tc_material_release(tc_material_handle h) {
    return store && tc_resource_store_release(store, h);
}

bool tc_material_unpublish(tc_material_handle h) {
    return store && tc_resource_store_unpublish(store, h);
}

bool tc_material_is_valid(tc_material_handle h) {
    return store && tc_resource_store_info(store, h, NULL);
}

bool tc_material_destroy(tc_material_handle h) {
    if (tc_material_is_valid(h))
        tc_log_error("tc_material_destroy: (%u,%u) has live owners, use tc_material_release", h.index, h.generation);
    return false;
}

bool tc_material_contains(const char* uuid) {
    return !tc_handle_is_invalid(tc_material_find(uuid));
}

size_t tc_material_count(void) {
    return store ? tc_resource_store_count(store) : 0;
}

const char* tc_material_get_uuid_str(tc_material_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) ? tc_intern_string(info.uuid) : NULL;
}

const char* tc_material_get_name_str(tc_material_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) ? info.name : NULL;
}

uint32_t tc_material_version(tc_material_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) ? (uint32_t)info.version : 0;
}

bool tc_material_is_loaded(tc_material_handle h) {
    return tc_material_version(h) != 0;
}

const tc_material* tc_material_read(tc_material_handle h) {
    return store ? tc_resource_snapshot_data(tc_resource_store_read(store, h)) : NULL;
}

const tc_material* tc_material_read_retain(const tc_material* version) {
    return version && tc_resource_snapshot_retain(version->_snapshot) ? version : NULL;
}

void tc_material_read_release(const tc_material* version) {
    if (version)
        tc_resource_snapshot_release(version->_snapshot);
}

const tc_material* tc_material_read_loaded(tc_material_handle h) {
    const tc_material* held = tc_material_read(h);
    if (held || !store || tc_handle_is_invalid(h))
        return held;
    return tc_material_request_load(h, TC_LOAD_ENSURE, NULL, NULL) == TC_LOAD_LOADED ? tc_material_read(h) : NULL;
}

const tc_material* tc_material_read_for_frame(tc_material_handle h) {
    const tc_material* held = tc_material_read(h);
    if (held || !store || tc_handle_is_invalid(h))
        return held;
    return tc_material_enqueue_load(h, NULL) == TC_LOAD_LOADED ? tc_material_read(h) : NULL;
}

bool tc_material_ensure_loaded(tc_material_handle h) {
    const tc_material* mat = tc_material_read_loaded(h);
    const bool ready = mat != NULL;
    tc_material_read_release(mat);
    return ready;
}

static void route_phases(tc_material* mat, const tc_material* publication) {
    for (size_t i = 0; i < mat->phase_count; ++i) {
        mat->phases[i].owner_version = publication;
        mat->phases[i].owner_material = mat->self_handle;
        mat->phases[i].owner_phase_index = i;
    }
}

// Takes the caller's retained base, even on failure. Only copy active phases,
// never the unused capacity of the fixed-size C representation.
static tc_material* make_edit(const tc_resource_record_info* info, const tc_material* base) {
    tc_material_storage* storage = malloc(sizeof(*storage));
    if (!storage) {
        tc_material_read_release(base);
        tc_log_error("tc_material: failed to allocate edit for '%s'", info->uuid);
        return NULL;
    }
    storage->strings = NULL;
    storage->base = base;
    storage->target = info->handle;
    storage->expected = (uint32_t)info->version;
    storage->dependencies.shader_count = storage->dependencies.texture_count = 0;
    for (size_t i = 0; i < TC_MATERIAL_MAX_PHASES; ++i)
        storage->added[i] = tc_shader_handle_invalid();
    tc_material* mat = &storage->data;
    if (base)
        memcpy(mat, base, offsetof(tc_material, phases) + base->phase_count * sizeof(tc_material_phase));
    else
        memset(mat, 0, offsetof(tc_material, phases));
    mat->_snapshot = NULL;
    mat->_edit = storage;
    mat->self_handle = info->handle;
    mat->header.version = storage->expected;
    memcpy(mat->header.uuid, info->uuid, sizeof(mat->header.uuid));
    mat->header.name = info->name;
    mat->header.is_loaded = true;
    route_phases(mat, NULL);
    return mat;
}

static const tc_material* read_published(tc_material_handle h, tc_resource_record_info* info) {
    const tc_resource_snapshot* held;
    if (!store || !tc_resource_store_read_info(store, h, info, &held))
        return NULL;
    if (!info->published || !held) {
        tc_resource_snapshot_release(held);
        tc_log_error("tc_material: no published data for '%s'", info->uuid);
        return NULL;
    }
    return tc_resource_snapshot_data(held);
}

bool tc_material_set_uniform_in_place(tc_material_handle h, size_t phase_index,
                                      const char* name, tc_uniform_type type, const void* value) {
    tc_resource_record_info info;
    tc_material* mat = (tc_material*)read_published(h, &info);
    if (!mat)
        return false;
    bool ok;
    if (phase_index == TC_MATERIAL_ALL_PHASES)
        ok = tc_material_set_uniform(mat, name, type, value);
    else if (phase_index < mat->phase_count)
        ok = tc_material_phase_set_uniform(&mat->phases[phase_index], name, type, value);
    else {
        tc_log_error("tc_material_set_uniform_in_place: missing phase %zu for '%s'", phase_index, info.uuid);
        ok = false;
    }
    tc_material_read_release(mat);
    return ok;
}

tc_material* tc_material_edit_begin(tc_material_handle h) {
    tc_resource_record_info info;
    const tc_material* base = read_published(h, &info);
    return base ? make_edit(&info, base) : NULL;
}

tc_material* tc_material_edit_empty(tc_material_handle h, uint32_t expected_version) {
    tc_resource_record_info info;
    if (!store || !tc_resource_store_info(store, h, &info) || !info.published || info.version != expected_version) {
        tc_log_error("tc_material_edit_empty: stale target (%u,%u)", h.index, h.generation);
        return NULL;
    }
    return make_edit(&info, NULL);
}

static void release_edit_inputs(const tc_material* base, const tc_shader_handle* added) {
    tc_material_read_release(base);
    for (size_t i = 0; i < TC_MATERIAL_MAX_PHASES; ++i)
        if (!tc_shader_handle_is_invalid(added[i]))
            tc_shader_release_handle(added[i]);
}

void tc_material_edit_discard(tc_material* edit) {
    if (!edit)
        return;
    tc_material_storage* storage = edit->_edit;
    if (!storage) {
        tc_log_error("tc_material_edit_discard: expected private edit");
        return;
    }
    release_edit_inputs(storage->base, storage->added);
    free(storage);
}

static bool commit_edit(tc_material* edit, const tc_resource_snapshot** retained) {
    tc_material_storage* storage = edit ? edit->_edit : NULL;
    tc_resource_record_info info;
    if (!storage || !store || storage->expected == UINT32_MAX ||
        !tc_resource_store_info(store, storage->target, &info) || !info.published ||
        info.version != storage->expected) {
        tc_log_error("tc_material_edit_commit: stale or invalid edit");
        return false;
    }
    if (!retain_dependencies(edit, &storage->dependencies)) {
        release_dependencies(&storage->dependencies);
        tc_log_error("tc_material_edit_commit: invalid payload or stale dependency of '%s'", info.uuid);
        return false;
    }

    // Neither record metadata nor the process intern table is required to
    // outlive detached publications.
    const char* name = edit->header.name;
    const char* path = edit->source_path;
    const size_t name_bytes = name ? strlen(name) + 1 : 0;
    const size_t path_bytes = path ? strlen(path) + 1 : 0;
    if (name_bytes || path_bytes) {
        storage->strings = malloc(name_bytes + path_bytes);
        if (!storage->strings) {
            release_dependencies(&storage->dependencies);
            tc_log_error("tc_material_edit_commit: cannot copy metadata");
            return false;
        }
        if (name)
            edit->header.name = memcpy(storage->strings, name, name_bytes);
        if (path)
            edit->source_path = memcpy(storage->strings + name_bytes, path, path_bytes);
    }

    // The store may already have disposed this publication when publish returns.
    const tc_material* base = storage->base;
    tc_shader_handle added[TC_MATERIAL_MAX_PHASES];
    memcpy(added, storage->added, sizeof(added));
    storage->base = NULL;
    edit->_edit = NULL;
    edit->self_handle = storage->target;
    edit->header.version = storage->expected + 1;
    memcpy(edit->header.uuid, info.uuid, sizeof(edit->header.uuid));
    route_phases(edit, edit);
    if (!tc_resource_store_publish_and_read(
            store, storage->target, storage->expected, storage, edit->header.name, &edit->_snapshot, retained)) {
        free(storage->strings);
        storage->strings = NULL;
        edit->header.name = name;
        edit->source_path = path;
        edit->_edit = storage;
        storage->base = base;
        edit->header.version = storage->expected;
        route_phases(edit, NULL);
        release_dependencies(&storage->dependencies);
        return false;
    }
    release_edit_inputs(base, added);
    return true;
}

bool tc_material_edit_commit(tc_material* edit) {
    return commit_edit(edit, NULL);
}

const tc_material* tc_material_edit_commit_read(tc_material* edit) {
    const tc_resource_snapshot* held;
    return commit_edit(edit, &held) ? tc_resource_snapshot_data(held) : NULL;
}

bool tc_material_set_name(tc_material_handle h, const char* name) {
    if (!store || !name)
        return false;
    if (!tc_material_is_loaded(h))
        return tc_resource_store_name_declaration(store, h, name);
    tc_material* edit = tc_material_edit_begin(h);
    if (!edit)
        return false;
    edit->header.name = name;
    if (tc_material_edit_commit(edit))
        return true;
    tc_material_edit_discard(edit);
    return false;
}

static tc_material_handle reserve_target(const char* uuid) {
    tc_material_init();
    if (!store)
        return TC_HANDLE_INVALID;
    if (uuid && *uuid)
        return tc_material_declare(uuid, NULL);
    char generated[TC_UUID_SIZE];
    do {
        enter_bootstrap();
        tc_generate_prefixed_uuid(generated, sizeof(generated), "mat", &next_uuid);
        leave_bootstrap();
    } while (tc_material_contains(generated));
    return tc_resource_store_declare_named(store, generated, NULL, true);
}

static tc_material_handle create_material(const char* uuid, const char* name, bool reuse) {
    if (reuse && (!uuid || !*uuid)) {
        tc_log_error("tc_material_get_or_create: UUID required");
        return TC_HANDLE_INVALID;
    }
    tc_material_handle h = reserve_target(uuid);
    if (tc_handle_is_invalid(h))
        return h;
    if (tc_material_is_loaded(h)) {
        if (reuse)
            return h;
        tc_log_error("tc_material_create: UUID '%s' already loaded", uuid);
    } else if (!name || !*name) {
        tc_log_error("tc_material_create: name is required");
    } else {
        tc_material* edit = tc_material_edit_empty(h, 0);
        if (edit) {
            edit->header.name = name;
            if (tc_material_edit_commit(edit))
                return h;
            tc_material_edit_discard(edit);
        }
        if (reuse && tc_material_is_loaded(h))
            return h;
    }
    tc_material_release(h);
    return TC_HANDLE_INVALID;
}

tc_material_handle tc_material_create(const char* uuid, const char* name) {
    return create_material(uuid, name, false);
}

tc_material_handle tc_material_get_or_create(const char* uuid, const char* name) {
    return create_material(uuid, name, true);
}

static bool publish_copy(tc_material_handle dst, uint32_t expected, const tc_material* source, const char* name) {
    tc_resource_record_info info;
    if (!store || !tc_resource_store_info(store, dst, &info) || !info.published || info.version != expected) {
        tc_log_error("tc_material_replace_content: stale target (%u,%u)", dst.index, dst.generation);
        return false;
    }
    const tc_material* held = tc_material_read_retain(source);
    if (!held) {
        tc_log_error("tc_material_replace_content: cannot retain source version");
        return false;
    }
    tc_material* edit = make_edit(&info, held);
    if (!edit)
        return false;
    edit->header.name = name;
    if (tc_material_edit_commit(edit))
        return true;
    tc_material_edit_discard(edit);
    return false;
}

bool tc_material_replace_content(tc_material_handle dst, uint32_t expected_version, tc_material_handle src) {
    const tc_material* source = tc_material_read_loaded(src);
    if (!source) {
        tc_log_error("tc_material_replace_content: source is unavailable");
        return false;
    }
    bool ok = publish_copy(dst, expected_version, source, source->header.name);
    tc_material_read_release(source);
    return ok;
}

tc_material_handle tc_material_copy(tc_material_handle src, const char* new_uuid) {
    const tc_material* source = tc_material_read_loaded(src);
    tc_material_handle h = tc_material_copy_version(source, new_uuid);
    tc_material_read_release(source);
    return h;
}

tc_material_handle tc_material_copy_version(const tc_material* source, const char* new_uuid) {
    if (!source || !source->header.name) {
        tc_log_error("tc_material_copy_version: source must be loaded and named");
        return TC_HANDLE_INVALID;
    }
    char name[256];
    snprintf(name, sizeof(name), "%s_copy", source->header.name);
    tc_material_handle h = reserve_target(new_uuid);
    if (!tc_handle_is_invalid(h) && !publish_copy(h, 0, source, name)) {
        tc_material_release(h);
        h = TC_HANDLE_INVALID;
    }
    return h;
}

bool tc_material_get_info(tc_material_handle h, tc_material_info* out) {
    tc_resource_record_info info;
    const tc_resource_snapshot* held;
    if (!out || !store || !tc_resource_store_read_info(store, h, &info, &held))
        return false;
    *out =
        (tc_material_info){.handle = h, .name = info.name, .ref_count = info.owners, .version = (uint32_t)info.version};
    memcpy(out->uuid, info.uuid, sizeof(out->uuid));
    const tc_material* mat = tc_resource_snapshot_data(held);
    if (mat) {
        out->is_loaded = true;
        out->phase_count = mat->phase_count;
        out->texture_count = mat->texture_handle_count;
        tc_resource_snapshot_release(held);
    }
    return true;
}

tc_material_info* tc_material_get_all_info(size_t* count) {
    if (!count)
        return NULL;
    *count = 0;
    if (!store)
        return NULL;
    size_t n;
    tc_handle* handles = tc_resource_store_handles(store, &n);
    if (!handles)
        return NULL;
    tc_material_info* infos = calloc(n, sizeof(*infos));
    if (infos) {
        for (size_t i = 0; i < n; ++i)
            if (tc_material_get_info(handles[i], &infos[*count]))
                ++*count;
    } else {
        tc_log_error("tc_material_get_all_info: allocation failed");
    }
    tc_resource_store_free_handles(handles);
    return infos;
}

void tc_material_free_all_info(tc_material_info* infos) {
    free(infos);
}

void tc_material_foreach(tc_material_iter_fn callback, void* user_data) {
    if (!store || !callback)
        return;
    size_t n;
    tc_handle* handles = tc_resource_store_handles(store, &n);
    for (size_t i = 0; i < n; ++i) {
        const tc_material* mat = tc_material_read(handles[i]);
        if (!mat)
            continue;
        bool more = callback(handles[i], mat, user_data);
        tc_material_read_release(mat);
        if (!more)
            break;
    }
    tc_resource_store_free_handles(handles);
}

// Phase operations
// ============================================================================

bool tc_phase_options_add(tc_phase_options* options, const char* mark, int32_t priority, tc_render_state state) {
    if (!options || options->count >= TC_MATERIAL_MAX_MARKS) {
        tc_log_error("tc_phase_options_add: invalid options or phase option capacity exceeded");
        return false;
    }
    if (!mark || !tc_phase_name_is_valid(mark, strlen(mark))) {
        tc_log_error("tc_phase_options_add: invalid phase name (maximum %d ASCII characters)", TC_PHASE_MARK_MAX - 1);
        return false;
    }
    for (size_t i = 0; i < options->count; ++i) {
        if (strcmp(options->entries[i].mark, mark) == 0) {
            tc_log_error("tc_phase_options_add: duplicate mark '%s'", mark);
            return false;
        }
    }
    tc_phase_option* entry = &options->entries[options->count++];
    memcpy(entry->mark, mark, strlen(mark) + 1);
    entry->priority = priority;
    entry->state = state;
    return true;
}

bool tc_material_phase_select_mark(tc_material_phase* phase, const char* mark) {
    if (!phase || !mark || !*mark || strlen(mark) >= TC_PHASE_MARK_MAX || phase->options.count > TC_MATERIAL_MAX_MARKS) {
        tc_log_error("tc_material_phase_select_mark: invalid phase or mark");
        return false;
    }
    const tc_phase_mask mask = tc_phase_find(mark);
    if (mask == TC_PHASE_NONE) {
        tc_log_error("tc_material_phase_select_mark: phase '%s' is not in the project registry", mark);
        return false;
    }
    if (phase->options.count) {
        size_t i = 0;
        while (i < phase->options.count && strcmp(phase->options.entries[i].mark, mark) != 0)
            ++i;
        if (i == phase->options.count) {
            tc_log_error("tc_material_phase_select_mark: mark '%s' is unavailable for phase '%s'",
                         mark, phase->options.entries[0].mark);
            return false;
        }
        phase->priority = phase->options.entries[i].priority;
        phase->state = phase->options.entries[i].state;
    }
    phase->phase = mask;
    memmove(phase->phase_mark, mark, strlen(mark) + 1);
    return true;
}

tc_material_phase*
tc_material_add_phase(tc_material* mat, tc_shader_handle shader, const char* phase_mark, int priority) {
    if (!mat || mat->phase_count >= TC_MATERIAL_MAX_PHASES) {
        return NULL;
    }

    const char* resolved_name = phase_mark ? phase_mark : "opaque";
    const size_t length = strlen(resolved_name);
    if (!tc_phase_name_is_valid(resolved_name, length)) {
        tc_log_error("tc_material_add_phase: invalid phase '%s' (maximum %d ASCII characters)",
                     resolved_name, TC_PHASE_MARK_MAX - 1);
        return NULL;
    }
    tc_phase_mask resolved_phase = tc_phase_find(resolved_name);
    if (resolved_phase == TC_PHASE_NONE) {
        tc_log(TC_LOG_ERROR, "tc_material_add_phase: phase '%s' is not present in the project registry", resolved_name);
        return NULL;
    }

    if (mat->_edit && !tc_shader_handle_is_invalid(shader)) {
        if (!tc_shader_acquire(shader)) {
            tc_log_error("tc_material_add_phase: stale shader");
            return NULL;
        }
        mat->_edit->added[mat->phase_count] = shader;
    }

    tc_material_phase* phase = &mat->phases[mat->phase_count];
    memset(phase, 0, sizeof(tc_material_phase));
    phase->owner_material = mat->self_handle;
    phase->owner_phase_index = mat->phase_count;

    phase->shader = shader;
    phase->phase = resolved_phase;
    phase->state = tc_render_state_opaque();
    phase->priority = priority;

    memcpy(phase->phase_mark, resolved_name, length + 1);

    mat->phase_count++;

    return phase;
}

bool tc_material_remove_phase(tc_material* mat, size_t index) {
    if (!mat || index >= mat->phase_count) {
        return false;
    }

    if (mat->_edit) {
        tc_shader_handle* added = mat->_edit->added;
        if (!tc_shader_handle_is_invalid(added[index]))
            tc_shader_release_handle(added[index]);
        for (size_t i = index; i + 1 < mat->phase_count; ++i)
            added[i] = added[i + 1];
        added[mat->phase_count - 1] = tc_shader_handle_invalid();
    }

    for (size_t i = index; i < mat->phase_count - 1; i++) {
        mat->phases[i] = mat->phases[i + 1];
        mat->phases[i].owner_material = mat->self_handle;
        mat->phases[i].owner_phase_index = i;
    }

    mat->phase_count--;

    return true;
}

size_t tc_material_get_phases_for_mark(const tc_material* mat,
                                       const char* mark,
                                       const tc_material_phase** out_phases,
                                       size_t max_count) {
    return tc_material_get_phases_for_phase(mat, tc_phase_find(mark), out_phases, max_count);
}

size_t tc_material_get_phases_for_phase(const tc_material* mat,
                                        tc_phase_mask phase,
                                        const tc_material_phase** out_phases,
                                        size_t max_count) {
    if (!mat || !tc_phase_is_single(phase) || !out_phases || max_count == 0) {
        return 0;
    }

    size_t count = 0;
    for (size_t i = 0; i < mat->phase_count && count < max_count; i++) {
        if (mat->phases[i].phase == phase) {
            out_phases[count++] = &mat->phases[i];
        }
    }

    // Sort by priority (simple bubble sort for small arrays)
    for (size_t i = 0; i + 1 < count; i++) {
        for (size_t j = 0; j + 1 < count - i; j++) {
            if (out_phases[j]->priority > out_phases[j + 1]->priority) {
                const tc_material_phase* tmp = out_phases[j];
                out_phases[j] = out_phases[j + 1];
                out_phases[j + 1] = tmp;
            }
        }
    }

    return count;
}

bool tc_material_find_phase_ref(const tc_material_phase* phase,
                                tc_material_handle* out_material,
                                size_t* out_phase_index) {
    if (out_material) {
        *out_material = tc_material_handle_invalid();
    }
    if (out_phase_index) {
        *out_phase_index = 0;
    }
    if (!phase || !phase->owner_version || tc_material_handle_is_invalid(phase->owner_material)) {
        return false;
    }

    const tc_material* material = phase->owner_version;
    if (!tc_material_handle_eq(material->self_handle, phase->owner_material) ||
        phase->owner_phase_index >= material->phase_count || &material->phases[phase->owner_phase_index] != phase) {
        return false;
    }
    if (out_material) {
        *out_material = phase->owner_material;
    }
    if (out_phase_index) {
        *out_phase_index = phase->owner_phase_index;
    }
    return true;
}

// ============================================================================
// Phase uniform/texture operations
// ============================================================================

bool tc_material_phase_set_uniform(tc_material_phase* phase,
                                   const char* name,
                                   tc_uniform_type type,
                                   const void* value) {
    if (!phase || !name || !value)
        return false;
    if (strlen(name) >= TC_UNIFORM_NAME_MAX) {
        tc_log(TC_LOG_ERROR, "tc_material_phase_set_uniform: name '%s' exceeds fixed capacity", name);
        return false;
    }

    tc_uniform_value* uniform = (tc_uniform_value*)tc_material_phase_find_uniform(phase, name);
    if (uniform && uniform->type != (uint8_t)type) {
        tc_log(TC_LOG_ERROR,
               "tc_material_phase_set_uniform: type mismatch for '%s' (existing=%u, requested=%u)",
               name,
               (unsigned)uniform->type,
               (unsigned)type);
        return false;
    }

    // Validate the type before allocating a new slot. This keeps failed
    // updates fully non-mutating, including uniform_count.
    switch (type) {
    case TC_UNIFORM_BOOL:
    case TC_UNIFORM_INT:
    case TC_UNIFORM_FLOAT:
    case TC_UNIFORM_VEC2:
    case TC_UNIFORM_VEC3:
    case TC_UNIFORM_VEC4:
    case TC_UNIFORM_MAT4:
    case TC_UNIFORM_SRGB_COLOR:
    case TC_UNIFORM_LINEAR_COLOR:
        break;
    default:
        tc_log(TC_LOG_ERROR, "tc_material_phase_set_uniform: unsupported type %u for '%s'", (unsigned)type, name);
        return false;
    }

    if (!uniform) {
        if (phase->uniform_count >= TC_MATERIAL_MAX_UNIFORMS) {
            tc_log(TC_LOG_ERROR, "tc_material_phase_set_uniform: uniform capacity exceeded for '%s'", name);
            return false;
        }
        uniform = &phase->uniforms[phase->uniform_count++];
        memset(uniform, 0, sizeof(*uniform));
        strncpy(uniform->name, name, TC_UNIFORM_NAME_MAX - 1);
        uniform->name[TC_UNIFORM_NAME_MAX - 1] = '\0';
    }

    uniform->type = (uint8_t)type;

    switch (type) {
    case TC_UNIFORM_BOOL:
        uniform->data.i = *(const int*)value ? 1 : 0;
        break;
    case TC_UNIFORM_INT:
        uniform->data.i = *(const int*)value;
        break;
    case TC_UNIFORM_FLOAT:
        uniform->data.f = *(const float*)value;
        break;
    case TC_UNIFORM_VEC2:
        memcpy(uniform->data.v2, value, sizeof(float) * 2);
        break;
    case TC_UNIFORM_VEC3:
        memcpy(uniform->data.v3, value, sizeof(float) * 3);
        break;
    case TC_UNIFORM_VEC4:
        memcpy(uniform->data.v4, value, sizeof(float) * 4);
        break;
    case TC_UNIFORM_SRGB_COLOR:
        memcpy(&uniform->data.srgb_color, value, sizeof(tc_srgb_color));
        break;
    case TC_UNIFORM_LINEAR_COLOR:
        memcpy(&uniform->data.linear_color, value, sizeof(tc_linear_color));
        break;
    case TC_UNIFORM_MAT4:
        memcpy(uniform->data.m4, value, sizeof(float) * 16);
        break;
    default:
        // Type was validated above; keep this defensive branch for future
        // additions to the enum.
        return false;
    }

    return true;
}

bool tc_material_phase_set_srgb_color(tc_material_phase* phase, const char* name, tc_srgb_color value) {
    return tc_material_phase_set_uniform(phase, name, TC_UNIFORM_SRGB_COLOR, &value);
}

bool tc_material_phase_set_linear_color(tc_material_phase* phase, const char* name, tc_linear_color value) {
    return tc_material_phase_set_uniform(phase, name, TC_UNIFORM_LINEAR_COLOR, &value);
}

bool tc_material_phase_get_srgb_color(const tc_material_phase* phase, const char* name, tc_srgb_color* out_value) {
    if (!phase || !name || !out_value)
        return false;
    for (size_t i = 0; i < phase->uniform_count; i++) {
        const tc_uniform_value* uniform = &phase->uniforms[i];
        if (strcmp(uniform->name, name) == 0) {
            if (uniform->type != TC_UNIFORM_SRGB_COLOR) {
                tc_log(TC_LOG_ERROR, "tc_material_phase_get_srgb_color: type mismatch for '%s'", name);
                return false;
            }
            *out_value = uniform->data.srgb_color;
            return true;
        }
    }
    return false;
}

bool tc_material_phase_get_linear_color(const tc_material_phase* phase, const char* name, tc_linear_color* out_value) {
    if (!phase || !name || !out_value)
        return false;
    for (size_t i = 0; i < phase->uniform_count; i++) {
        const tc_uniform_value* uniform = &phase->uniforms[i];
        if (strcmp(uniform->name, name) == 0) {
            if (uniform->type != TC_UNIFORM_LINEAR_COLOR) {
                tc_log(TC_LOG_ERROR, "tc_material_phase_get_linear_color: type mismatch for '%s'", name);
                return false;
            }
            *out_value = uniform->data.linear_color;
            return true;
        }
    }
    return false;
}

bool tc_material_phase_set_texture(tc_material_phase* phase, const char* name, tc_texture_handle texture) {
    if (!phase || !name)
        return false;
    if (!tc_material_phase_accepts_texture(phase, name, texture)) {
        return false;
    }

    tc_material_texture* tex = (tc_material_texture*)tc_material_phase_find_texture(phase, name);
    if (!tex) {
        if (phase->texture_count >= TC_MATERIAL_MAX_TEXTURES) {
            return false;
        }
        tex = &phase->textures[phase->texture_count++];
        memset(tex, 0, sizeof(*tex));
        strncpy(tex->name, name, TC_UNIFORM_NAME_MAX - 1);
        tex->name[TC_UNIFORM_NAME_MAX - 1] = '\0';
    }

    if (tex->has_expected_encoding && !tc_texture_handle_is_invalid(texture)) {
        tc_texture_encoding encoding;
        if (tc_texture_get_encoding(texture, &encoding) && encoding != tex->expected_encoding) {
            tc_log(TC_LOG_WARN,
                   "tc_material_phase_set_texture: slot '%s' expects %s but "
                   "texture is %s; binding it unchanged",
                   name,
                   tex->expected_encoding == TC_TEXTURE_ENCODING_SRGB ? "sRGB" : "Linear",
                   encoding == TC_TEXTURE_ENCODING_SRGB ? "sRGB" : "Linear");
        }
    }

    tex->texture = texture;
    return true;
}

bool tc_material_phase_declare_texture(tc_material_phase* phase,
                                       const char* name,
                                       tc_texture_encoding expected_encoding) {
    if (!phase || !name || name[0] == '\0') {
        tc_log(TC_LOG_ERROR, "tc_material_phase_declare_texture: phase and name are required");
        return false;
    }
    if (expected_encoding != TC_TEXTURE_ENCODING_LINEAR && expected_encoding != TC_TEXTURE_ENCODING_SRGB) {
        tc_log(TC_LOG_ERROR,
               "tc_material_phase_declare_texture: unsupported encoding %u for slot '%s'",
               (unsigned)expected_encoding,
               name);
        return false;
    }

    if (!tc_material_phase_declare_texture_slot(phase, name))
        return false;
    tc_material_texture* slot = (tc_material_texture*)tc_material_phase_find_texture(phase, name);
    if (slot->has_expected_encoding && slot->expected_encoding != (uint8_t)expected_encoding) {
        tc_log(TC_LOG_ERROR, "tc_material_phase_declare_texture: conflicting encoding contract for slot '%s'", name);
        return false;
    }

    if (!tc_texture_handle_is_invalid(slot->texture)) {
        tc_texture_encoding encoding;
        if (!tc_texture_is_valid(slot->texture)) {
            tc_log(TC_LOG_ERROR,
                   "tc_material_phase_declare_texture: stale existing texture "
                   "for slot '%s'",
                   name);
            return false;
        }
        if (tc_texture_get_encoding(slot->texture, &encoding) && encoding != (uint8_t)expected_encoding) {
            tc_log(TC_LOG_WARN,
                   "tc_material_phase_declare_texture: existing texture for slot '%s' "
                   "does not match %s encoding; keeping the binding unchanged",
                   name,
                   expected_encoding == TC_TEXTURE_ENCODING_SRGB ? "sRGB" : "Linear");
        }
    }

    slot->has_expected_encoding = 1;
    slot->expected_encoding = (uint8_t)expected_encoding;
    return true;
}

bool tc_material_phase_declare_texture_slot(tc_material_phase* phase, const char* name) {
    if (!phase || !name || name[0] == '\0') {
        tc_log(TC_LOG_ERROR, "tc_material_phase_declare_texture_slot: phase and name are required");
        return false;
    }
    tc_material_texture* slot = (tc_material_texture*)tc_material_phase_find_texture(phase, name);
    if (!slot) {
        if (phase->texture_count >= TC_MATERIAL_MAX_TEXTURES) {
            tc_log(
                TC_LOG_ERROR, "tc_material_phase_declare_texture_slot: texture slot capacity exceeded for '%s'", name);
            return false;
        }
        slot = &phase->textures[phase->texture_count++];
        memset(slot, 0, sizeof(*slot));
        slot->texture = tc_texture_handle_invalid();
        strncpy(slot->name, name, TC_UNIFORM_NAME_MAX - 1);
        slot->name[TC_UNIFORM_NAME_MAX - 1] = '\0';
    }
    slot->is_declared = 1;
    return true;
}

bool tc_material_phase_accepts_texture(const tc_material_phase* phase, const char* name, tc_texture_handle texture) {
    if (!phase || !name || name[0] == '\0')
        return false;
    const tc_material_texture* slot = NULL;
    for (size_t i = 0; i < phase->texture_count; ++i) {
        if (strcmp(phase->textures[i].name, name) == 0) {
            slot = &phase->textures[i];
            break;
        }
    }
    if (!slot) {
        if (phase->texture_count >= TC_MATERIAL_MAX_TEXTURES) {
            tc_log(TC_LOG_ERROR, "tc_material_phase_set_texture: texture slot capacity exceeded for '%s'", name);
            return false;
        }
        return true;
    }
    if (!slot->has_expected_encoding || tc_texture_handle_is_invalid(texture)) {
        return true;
    }

    // A cold declaration can be bound before its pixel encoding is known.
    if (!tc_texture_is_valid(texture)) {
        tc_log_error("tc_material_phase_set_texture: stale texture handle for slot '%s'", name);
        return false;
    }
    return true;
}

void tc_material_phase_make_transparent(tc_material_phase* phase) {
    if (!phase)
        return;
    phase->state = tc_render_state_transparent();
}

// ============================================================================
// Material uniform/texture operations
// ============================================================================

const tc_material_phase* tc_material_find_phase(const tc_material* mat, const char* mark) {
    if (!mat || !mark)
        return NULL;

    for (size_t i = 0; i < mat->phase_count; i++) {
        if (strcmp(mat->phases[i].phase_mark, mark) == 0) {
            return &mat->phases[i];
        }
    }
    return NULL;
}

bool tc_material_set_uniform(tc_material* mat, const char* name, tc_uniform_type type, const void* value) {
    if (!mat || !mat->phase_count || !name || !value)
        return false;
    for (size_t i = 0; i < mat->phase_count; ++i) {
        const tc_material_phase* phase = &mat->phases[i];
        const tc_uniform_value* uniform = tc_material_phase_find_uniform(phase, name);
        if (uniform ? uniform->type != type : phase->uniform_count >= TC_MATERIAL_MAX_UNIFORMS) {
            tc_log_error("tc_material_set_uniform: incompatible type or capacity for '%s'", name);
            return false;
        }
    }
    for (size_t i = 0; i < mat->phase_count; i++)
        if (!tc_material_phase_set_uniform(&mat->phases[i], name, type, value))
            return false;
    return true;
}

bool tc_material_set_srgb_color(tc_material* mat, const char* name, tc_srgb_color value) {
    if (!mat || !name)
        return false;
    if (strlen(name) >= TC_UNIFORM_NAME_MAX) {
        tc_log(TC_LOG_ERROR, "tc_material_set_srgb_color: name exceeds fixed capacity");
        return false;
    }
    for (size_t i = 0; i < mat->phase_count; i++) {
        const tc_uniform_value* uniform = tc_material_phase_find_uniform(&mat->phases[i], name);
        if (uniform && uniform->type != TC_UNIFORM_SRGB_COLOR) {
            tc_log(TC_LOG_ERROR, "tc_material_set_srgb_color: type mismatch for '%s'", name);
            return false;
        }
        if (!uniform && mat->phases[i].uniform_count >= TC_MATERIAL_MAX_UNIFORMS) {
            tc_log(TC_LOG_ERROR, "tc_material_set_srgb_color: uniform capacity exceeded for '%s'", name);
            return false;
        }
    }
    bool updated = false;
    for (size_t i = 0; i < mat->phase_count; i++) {
        if (!tc_material_phase_set_srgb_color(&mat->phases[i], name, value))
            return false;
        updated = true;
    }
    return updated;
}

bool tc_material_set_linear_color(tc_material* mat, const char* name, tc_linear_color value) {
    if (!mat || !name)
        return false;
    if (strlen(name) >= TC_UNIFORM_NAME_MAX) {
        tc_log(TC_LOG_ERROR, "tc_material_set_linear_color: name exceeds fixed capacity");
        return false;
    }
    for (size_t i = 0; i < mat->phase_count; i++) {
        const tc_uniform_value* uniform = tc_material_phase_find_uniform(&mat->phases[i], name);
        if (uniform && uniform->type != TC_UNIFORM_LINEAR_COLOR) {
            tc_log(TC_LOG_ERROR, "tc_material_set_linear_color: type mismatch for '%s'", name);
            return false;
        }
        if (!uniform && mat->phases[i].uniform_count >= TC_MATERIAL_MAX_UNIFORMS) {
            tc_log(TC_LOG_ERROR, "tc_material_set_linear_color: uniform capacity exceeded for '%s'", name);
            return false;
        }
    }
    bool updated = false;
    for (size_t i = 0; i < mat->phase_count; i++) {
        if (!tc_material_phase_set_linear_color(&mat->phases[i], name, value))
            return false;
        updated = true;
    }
    return updated;
}

bool tc_material_get_srgb_color(const tc_material* mat, const char* name, tc_srgb_color* out_value) {
    if (!mat || mat->phase_count == 0)
        return false;
    return tc_material_phase_get_srgb_color(&mat->phases[0], name, out_value);
}

bool tc_material_get_linear_color(const tc_material* mat, const char* name, tc_linear_color* out_value) {
    if (!mat || mat->phase_count == 0)
        return false;
    return tc_material_phase_get_linear_color(&mat->phases[0], name, out_value);
}

size_t tc_material_set_texture(tc_material* mat, const char* name, tc_texture_handle texture) {
    if (!mat || !name || mat->phase_count == 0)
        return 0;

    bool has_declared_schema = false;
    bool target_is_declared = false;
    for (size_t phase_index = 0; phase_index < mat->phase_count; ++phase_index) {
        const tc_material_phase* phase = &mat->phases[phase_index];
        for (size_t slot_index = 0; slot_index < phase->texture_count; ++slot_index) {
            const tc_material_texture* slot = &phase->textures[slot_index];
            if (!slot->is_declared)
                continue;
            has_declared_schema = true;
            if (strcmp(slot->name, name) == 0) {
                target_is_declared = true;
            }
        }
    }
    if (has_declared_schema && !target_is_declared) {
        tc_log(TC_LOG_ERROR, "tc_material_set_texture: slot '%s' is not present in canonical schema", name);
        return 0;
    }

    bool has_material_slot = false;
    for (size_t i = 0; i < mat->texture_handle_count; ++i) {
        if (strcmp(mat->texture_handles[i].name, name) == 0) {
            has_material_slot = true;
            break;
        }
    }
    if (!has_material_slot && mat->texture_handle_count >= TC_MATERIAL_MAX_TEXTURES) {
        tc_log(TC_LOG_ERROR, "tc_material_set_texture: inspector texture slot capacity exceeded for '%s'", name);
        return 0;
    }

    for (size_t i = 0; i < mat->phase_count; i++) {
        if (!tc_material_phase_accepts_texture(&mat->phases[i], name, texture)) {
            return 0;
        }
    }
    for (size_t i = 0; i < mat->phase_count; i++) {
        if (!tc_material_phase_set_texture(&mat->phases[i], name, texture)) {
            tc_log(TC_LOG_ERROR, "tc_material_set_texture: failed to bind slot '%s' after validation", name);
            return 0;
        }
    }

    tc_material_texture* th = NULL;
    for (size_t i = 0; i < mat->texture_handle_count; i++) {
        if (strcmp(mat->texture_handles[i].name, name) == 0) {
            th = &mat->texture_handles[i];
            break;
        }
    }
    if (!th && mat->texture_handle_count < TC_MATERIAL_MAX_TEXTURES) {
        th = &mat->texture_handles[mat->texture_handle_count++];
        memset(th, 0, sizeof(*th));
        strncpy(th->name, name, TC_UNIFORM_NAME_MAX - 1);
        th->name[TC_UNIFORM_NAME_MAX - 1] = '\0';
    }
    if (th) {
        th->texture = texture;
    }

    // An explicit ordinary texture assignment replaces a symbolic source.
    tc_material_clear_texture_source(mat, name);

    return mat->phase_count;
}

const tc_material_texture_source* tc_material_find_texture_source(const tc_material* mat, const char* uniform_name) {
    if (!mat || !uniform_name)
        return NULL;
    for (size_t i = 0; i < mat->texture_source_count; ++i) {
        if (strcmp(mat->texture_sources[i].uniform_name, uniform_name) == 0)
            return &mat->texture_sources[i];
    }
    return NULL;
}

bool tc_material_clear_texture_source(tc_material* mat, const char* uniform_name) {
    if (!mat || !uniform_name)
        return false;
    for (size_t i = 0; i < mat->texture_source_count; ++i) {
        if (strcmp(mat->texture_sources[i].uniform_name, uniform_name) != 0)
            continue;
        if (i + 1 < mat->texture_source_count) {
            memmove(&mat->texture_sources[i],
                    &mat->texture_sources[i + 1],
                    (mat->texture_source_count - i - 1) * sizeof(mat->texture_sources[0]));
        }
        --mat->texture_source_count;
        memset(&mat->texture_sources[mat->texture_source_count], 0, sizeof(mat->texture_sources[0]));

        return true;
    }
    return false;
}

bool tc_material_set_texture_source(
    tc_material* mat, const char* uniform_name, const char* kind, const char* source_name, const char* channel) {
    if (!mat || !uniform_name || !uniform_name[0] || !kind || !kind[0] || !source_name || !source_name[0] || !channel ||
        !channel[0]) {
        tc_log(TC_LOG_ERROR, "tc_material_set_texture_source: all fields are required");
        return false;
    }
    if (strlen(uniform_name) >= TC_UNIFORM_NAME_MAX || strlen(kind) >= TC_MATERIAL_TEXTURE_SOURCE_KIND_MAX ||
        strlen(source_name) >= TC_MATERIAL_TEXTURE_SOURCE_NAME_MAX ||
        strlen(channel) >= TC_MATERIAL_TEXTURE_SOURCE_CHANNEL_MAX) {
        tc_log(TC_LOG_ERROR, "tc_material_set_texture_source: one or more fields exceed their fixed capacity");
        return false;
    }

    bool declared = false;
    for (size_t phase_index = 0; phase_index < mat->phase_count && !declared; ++phase_index) {
        const tc_material_texture* slot = tc_material_phase_find_texture(&mat->phases[phase_index], uniform_name);
        declared = slot && slot->is_declared;
    }
    if (!declared) {
        tc_log(
            TC_LOG_ERROR, "tc_material_set_texture_source: slot '%s' is not present in canonical schema", uniform_name);
        return false;
    }

    tc_material_texture_source* source = NULL;
    for (size_t i = 0; i < mat->texture_source_count; ++i) {
        if (strcmp(mat->texture_sources[i].uniform_name, uniform_name) == 0) {
            source = &mat->texture_sources[i];
            break;
        }
    }
    if (!source) {
        if (mat->texture_source_count >= TC_MATERIAL_MAX_TEXTURES) {
            tc_log(TC_LOG_ERROR, "tc_material_set_texture_source: source capacity exceeded for '%s'", uniform_name);
            return false;
        }
        source = &mat->texture_sources[mat->texture_source_count++];
    }
    memset(source, 0, sizeof(*source));
    strncpy(source->uniform_name, uniform_name, sizeof(source->uniform_name) - 1);
    strncpy(source->kind, kind, sizeof(source->kind) - 1);
    strncpy(source->source_name, source_name, sizeof(source->source_name) - 1);
    strncpy(source->channel, channel, sizeof(source->channel) - 1);

    return true;
}

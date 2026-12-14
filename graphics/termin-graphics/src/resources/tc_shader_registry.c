// A shader record is identity only. All authored state, including reflection
// imported from a package, belongs to an independently retained version.
#include "tc_shader_resource_layout_internal.h"
#include "tc_shader_storage_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>
#include <tcbase/tc_registry_utils.h>
#include <tcbase/tc_string.h>

static _Atomic(tc_resource_store*) store;
static tc_pool_generation_epoch epoch;
static registry_mutex bootstrap_mutex = REGISTRY_MUTEX_INITIALIZER;
static uint64_t next_uuid = 1;

// Also used for device-local reflection copies. The first member is the
// public read view. All pointer fields are owned, including diagnostic names.
typedef struct tc_shader_storage {
    tc_shader data;
    tc_shader_handle target;
    uint32_t expected;
    char* name;
    char* path;
} tc_shader_storage;

static void tc_shader_surface_producer_free_contents(tc_shader_surface_producer* producer);

// Duplicate a string (NULL-safe)
static char* dup_string(const char* s) {
    if (!s || s[0] == '\0')
        return NULL;
    size_t len = strlen(s) + 1;
    char* copy = (char*)malloc(len);
    if (copy)
        memcpy(copy, s, len);
    return copy;
}

static bool tc_shader_language_valid(tc_shader_language language) {
    return language == TC_SHADER_LANGUAGE_GLSL || language == TC_SHADER_LANGUAGE_SLANG ||
           language == TC_SHADER_LANGUAGE_HLSL;
}

static bool tc_shader_artifact_policy_valid(tc_shader_artifact_policy policy) {
    return policy == TC_SHADER_ARTIFACT_OPTIONAL || policy == TC_SHADER_ARTIFACT_REQUIRED;
}

// Free shader internal data (sources)
static void shader_free_data(tc_shader* shader) {
    if (!shader)
        return;
    tc_shader_clear_contract(shader);
    tc_shader_surface_producer_free_contents(&shader->surface_producer);
    shader->has_surface_producer = 0;
    shader->program_role = TC_SHADER_PROGRAM_EXECUTABLE;
    if (shader->vertex_source) {
        free(shader->vertex_source);
        shader->vertex_source = NULL;
    }
    if (shader->fragment_source) {
        free(shader->fragment_source);
        shader->fragment_source = NULL;
    }
    if (shader->geometry_source) {
        free(shader->geometry_source);
        shader->geometry_source = NULL;
    }
    if (shader->vertex_entry) {
        free(shader->vertex_entry);
        shader->vertex_entry = NULL;
    }
    if (shader->fragment_entry) {
        free(shader->fragment_entry);
        shader->fragment_entry = NULL;
    }
    if (shader->geometry_entry) {
        free(shader->geometry_entry);
        shader->geometry_entry = NULL;
    }
    if (shader->material_ubo_entries) {
        free(shader->material_ubo_entries);
        shader->material_ubo_entries = NULL;
    }
    shader->material_ubo_entry_count = 0;
    shader->material_ubo_block_size = 0;
    if (shader->resource_bindings) {
        for (uint32_t i = 0; i < shader->resource_binding_count; ++i) {
            if (shader->resource_bindings[i].fields) {
                free(shader->resource_bindings[i].fields);
                shader->resource_bindings[i].fields = NULL;
            }
        }
        free(shader->resource_bindings);
        shader->resource_bindings = NULL;
    }
    shader->resource_binding_count = 0;
    shader->has_resource_layout = 0;
}

// ============================================================================
// Hash computation (FNV-1a)
// ============================================================================

static uint64_t fnv1a_string(const char* str, uint64_t hash) {
    if (!str)
        return hash;
    while (*str) {
        hash ^= (uint8_t)*str++;
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

static uint64_t fnv1a_u32(uint32_t value, uint64_t hash) {
    for (uint32_t i = 0; i < 4; i++) {
        hash ^= (uint8_t)((value >> (i * 8)) & 0xffu);
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

static uint64_t fnv1a_u64(uint64_t value, uint64_t hash) {
    for (uint32_t i = 0; i < 8; i++) {
        hash ^= (uint8_t)((value >> (i * 8)) & 0xffu);
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

void tc_shader_compute_hash(const char* vertex_source,
                            const char* fragment_source,
                            const char* geometry_source,
                            char* hash_out) {
    uint64_t hash = 0xcbf29ce484222325ULL; // FNV offset basis

    hash = fnv1a_string(vertex_source, hash);
    hash = fnv1a_string("::", hash); // separator
    hash = fnv1a_string(fragment_source, hash);
    hash = fnv1a_string("::", hash);
    hash = fnv1a_string(geometry_source, hash);

    snprintf(hash_out, TC_SHADER_HASH_LEN, "%016llx", (unsigned long long)hash);
}

static void tc_shader_compute_identity_hash(const tc_shader_source_desc* desc,
                                            tc_shader_language language,
                                            tc_shader_artifact_policy artifact_policy,
                                            char* hash_out) {
    const char* ve = (desc->vertex_entry && desc->vertex_entry[0]) ? desc->vertex_entry : "main";
    const char* fe = (desc->fragment_entry && desc->fragment_entry[0]) ? desc->fragment_entry : "main";
    const char* ge = (desc->geometry_entry && desc->geometry_entry[0]) ? desc->geometry_entry : "main";
    const bool default_entries = strcmp(ve, "main") == 0 && strcmp(fe, "main") == 0 && strcmp(ge, "main") == 0;

    if (language == TC_SHADER_LANGUAGE_GLSL && artifact_policy == TC_SHADER_ARTIFACT_OPTIONAL && default_entries) {
        tc_shader_compute_hash(desc->vertex_source, desc->fragment_source, desc->geometry_source, hash_out);
        return;
    }

    uint64_t hash = 0xcbf29ce484222325ULL;

    hash = fnv1a_string(desc->vertex_source, hash);
    hash = fnv1a_string("::", hash);
    hash = fnv1a_string(desc->fragment_source, hash);
    hash = fnv1a_string("::", hash);
    hash = fnv1a_string(desc->geometry_source, hash);
    hash = fnv1a_string("::meta::", hash);
    hash = fnv1a_u32((uint32_t)language, hash);
    hash = fnv1a_string("::", hash);
    hash = fnv1a_u32((uint32_t)artifact_policy, hash);
    hash = fnv1a_string("::entry::", hash);
    hash = fnv1a_string(ve, hash);
    hash = fnv1a_string("::", hash);
    hash = fnv1a_string(fe, hash);
    hash = fnv1a_string("::", hash);
    hash = fnv1a_string(ge, hash);

    snprintf(hash_out, TC_SHADER_HASH_LEN, "%016llx", (unsigned long long)hash);
}

static uint64_t fnv1a_resource_requirement(const tc_shader_resource_requirement* resource, uint64_t hash) {
    hash = fnv1a_string(resource->name, hash);
    hash = fnv1a_u32(resource->kind, hash);
    hash = fnv1a_u32(resource->scope, hash);
    hash = fnv1a_u32(resource->stage_mask, hash);
    hash = fnv1a_u32(resource->size, hash);
    hash = fnv1a_u32(resource->element_stride, hash);
    hash = fnv1a_u32(resource->field_count, hash);
    for (uint32_t field_index = 0; resource->fields && field_index < resource->field_count; ++field_index) {
        const tc_shader_resource_field* field = &resource->fields[field_index];
        hash = fnv1a_string(field->name, hash);
        hash = fnv1a_string(field->type, hash);
        hash = fnv1a_u32(field->offset, hash);
        hash = fnv1a_u32(field->size, hash);
    }
    return hash;
}

static void tc_shader_compute_extended_identity_hash(const tc_shader_source_desc* sources,
                                                     tc_shader_language language,
                                                     tc_shader_artifact_policy artifact_policy,
                                                     const tc_shader_surface_producer_desc* producer,
                                                     char* hash_out) {
    tc_shader_compute_identity_hash(sources, language, artifact_policy, hash_out);
    if (!producer) {
        return;
    }

    uint64_t hash = 0xcbf29ce484222325ULL;
    hash = fnv1a_string(hash_out, hash);
    hash = fnv1a_string("::surface-producer::", hash);
    hash = fnv1a_u32(producer->schema_version, hash);
    hash = fnv1a_string(producer->contract_id, hash);
    hash = fnv1a_u32(producer->contract_version, hash);
    hash = fnv1a_string(producer->surface_type_name, hash);
    hash = fnv1a_string(producer->evaluator_entry, hash);
    hash = fnv1a_string(producer->evaluator_source, hash);
    hash = fnv1a_string(producer->source_identity, hash);
    hash = fnv1a_u32(producer->fragment_input_count, hash);
    for (uint32_t input_index = 0; producer->fragment_inputs && input_index < producer->fragment_input_count;
         ++input_index) {
        hash = fnv1a_string(producer->fragment_inputs[input_index].semantic, hash);
        hash = fnv1a_u32(producer->fragment_inputs[input_index].type, hash);
    }
    hash = fnv1a_u32(producer->resource_count, hash);
    uint64_t resource_set_hash = 0;
    for (uint32_t resource_index = 0; producer->resources && resource_index < producer->resource_count;
         ++resource_index) {
        const uint64_t resource_hash =
            fnv1a_resource_requirement(&producer->resources[resource_index], 0xcbf29ce484222325ULL);
        resource_set_hash ^= resource_hash + 0x9e3779b97f4a7c15ULL + (resource_hash << 6u) + (resource_hash >> 2u);
    }
    hash = fnv1a_u64(resource_set_hash, hash);
    snprintf(hash_out, TC_SHADER_HASH_LEN, "%016llx", (unsigned long long)hash);
}

void tc_shader_update_hash(tc_shader* shader) {
    if (!shader)
        return;
    const tc_shader_source_desc desc = {shader->vertex_source,
                                        shader->fragment_source,
                                        shader->geometry_source,
                                        shader->name,
                                        shader->source_path,
                                        shader->vertex_entry,
                                        shader->fragment_entry,
                                        shader->geometry_entry};
    tc_shader_surface_producer_desc producer;
    const tc_shader_surface_producer_desc* producer_ptr = NULL;
    if (shader->has_surface_producer) {
        memset(&producer, 0, sizeof(producer));
        producer.schema_version = shader->surface_producer.schema_version;
        producer.contract_id = shader->surface_producer.contract_id;
        producer.contract_version = shader->surface_producer.contract_version;
        producer.surface_type_name = shader->surface_producer.surface_type_name;
        producer.evaluator_entry = shader->surface_producer.evaluator_entry;
        producer.evaluator_source = shader->surface_producer.evaluator_source;
        producer.source_identity = shader->surface_producer.source_identity;
        producer.fragment_inputs = shader->surface_producer.fragment_inputs;
        producer.fragment_input_count = shader->surface_producer.fragment_input_count;
        producer.resources = shader->surface_producer.resources;
        producer.resource_count = shader->surface_producer.resource_count;
        producer_ptr = &producer;
    }
    tc_shader_compute_extended_identity_hash(&desc,
                                             (tc_shader_language)shader->language,
                                             (tc_shader_artifact_policy)shader->artifact_policy,
                                             producer_ptr,
                                             shader->source_hash);
}

// ============================================================================
// Lifecycle
// ============================================================================

static dependency_hooks hooks = DEPENDENCY_HOOKS_INIT;
_Static_assert(TC_MAX_SHADER_DESTROY_HOOKS == sizeof(hooks.hooks) / sizeof(*hooks.hooks), "hook capacity");

bool tc_shader_registry_add_destroy_hook(tc_shader_destroy_hook_fn cb, void* user) {
    return dependency_add_hook(&hooks, cb, user);
}

void tc_shader_registry_remove_destroy_hook(tc_shader_destroy_hook_fn cb, void* user) {
    dependency_remove_hook(&hooks, cb, user);
}

static void dispose_shader(void* payload) {
    tc_shader* shader = payload;
    dependency_notify(&hooks, shader->pool_index, shader->pool_generation, shader->version);
    tc_shader_free_clone(shader);
}

void tc_shader_init(void) {
    registry_lock(&bootstrap_mutex);
    if (!store)
        store = tc_resource_store_create(&epoch, dispose_shader);
    registry_unlock(&bootstrap_mutex);
}

void tc_shader_shutdown(void) {
    // Bootstrap and teardown are externally serialized. Versions can still
    // outlive close, including versions retained by the previous frame.
    tc_resource_store* closing = store;
    store = NULL;
    tc_resource_store_close(closing);
}

tc_shader_handle tc_shader_find(const char* uuid) {
    return store ? tc_resource_store_find(store, uuid) : TC_HANDLE_INVALID;
}
tc_shader_handle tc_shader_find_by_name(const char* name) {
    return store && name && *name ? tc_resource_store_find_name(store, name) : TC_HANDLE_INVALID;
}
bool tc_shader_contains(const char* uuid) {
    return !tc_handle_is_invalid(tc_shader_find(uuid));
}
size_t tc_shader_count(void) {
    return store ? tc_resource_store_count(store) : 0;
}
bool tc_shader_acquire(tc_shader_handle h) {
    return store && tc_resource_store_acquire(store, h);
}
bool tc_shader_release_handle(tc_shader_handle h) {
    return store && tc_resource_store_release(store, h);
}
bool tc_shader_unpublish(tc_shader_handle h) {
    return store && tc_resource_store_unpublish(store, h);
}
bool tc_shader_is_valid(tc_shader_handle h) {
    return store && tc_resource_store_info(store, h, NULL);
}
uint32_t tc_shader_version(tc_shader_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) ? (uint32_t)info.version : 0;
}
uint32_t tc_shader_owner_count(tc_shader_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) ? info.owners : 0;
}

const tc_shader* tc_shader_read(tc_shader_handle h) {
    return store ? tc_resource_snapshot_data(tc_resource_store_read(store, h)) : NULL;
}
const tc_shader* tc_shader_read_retain(const tc_shader* data) {
    return data && tc_resource_snapshot_retain(data->_snapshot) ? data : NULL;
}
void tc_shader_read_release(const tc_shader* data) {
    if (data)
        tc_resource_snapshot_release(data->_snapshot);
}

static tc_handle shader_handle(const tc_shader* data) {
    return (tc_handle){data->pool_index, data->pool_generation};
}
static bool copy_metadata(tc_shader_storage* storage) {
    tc_shader* d = &storage->data;
    if (d->name == storage->name && d->source_path == storage->path)
        return true;
    char* name = dup_string(d->name);
    char* path = dup_string(d->source_path);
    if ((d->name && *d->name && !name) || (d->source_path && *d->source_path && !path)) {
        free(name);
        free(path);
        tc_log_error("tc_shader: metadata allocation failed");
        return false;
    }
    free(storage->name);
    free(storage->path);
    d->name = storage->name = name;
    d->source_path = storage->path = path;
    return true;
}

void tc_shader_free_clone(tc_shader* copy) {
    if (!copy)
        return;
    tc_shader_storage* storage = (tc_shader_storage*)copy;
    shader_free_data(copy);
    free(storage->name);
    free(storage->path);
    free(storage);
}

tc_shader* tc_shader_clone(const tc_shader* source) {
    if (!source)
        return NULL;
    tc_shader_storage* storage = calloc(1, sizeof(*storage));
    if (!storage) {
        tc_log_error("tc_shader_clone: allocation failed");
        return NULL;
    }
    tc_shader* d = &storage->data;
    *d = *source;
    d->_edit = NULL;
    d->_snapshot = NULL;
    d->material_ubo_entries = NULL;
    d->resource_bindings = NULL;
    d->contract = (tc_shader_contract){0};
    d->surface_producer = (tc_shader_surface_producer){0};
    d->has_contract = d->has_surface_producer = 0;
    d->vertex_source = dup_string(source->vertex_source);
    d->fragment_source = dup_string(source->fragment_source);
    d->geometry_source = dup_string(source->geometry_source);
    d->vertex_entry = dup_string(source->vertex_entry);
    d->fragment_entry = dup_string(source->fragment_entry);
    d->geometry_entry = dup_string(source->geometry_entry);
    if ((source->vertex_source && *source->vertex_source && !d->vertex_source) ||
        (source->fragment_source && *source->fragment_source && !d->fragment_source) ||
        (source->geometry_source && *source->geometry_source && !d->geometry_source) ||
        (source->vertex_entry && *source->vertex_entry && !d->vertex_entry) ||
        (source->fragment_entry && *source->fragment_entry && !d->fragment_entry) ||
        (source->geometry_entry && *source->geometry_entry && !d->geometry_entry) || !copy_metadata(storage) ||
        !tc_shader_set_material_ubo_layout(
            d, source->material_ubo_entries, source->material_ubo_entry_count, source->material_ubo_block_size) ||
        !tc_shader_set_resource_layout(d, source->resource_bindings, source->resource_binding_count))
        goto fail;
    d->has_resource_layout = source->has_resource_layout;
    if (source->has_contract) {
        const tc_shader_contract* c = &source->contract;
        const tc_shader_contract_desc desc = {c->schema_version,
                                              c->source_kind,
                                              c->vertex_inputs,
                                              c->vertex_input_count,
                                              c->resources,
                                              c->resource_count,
                                              c->debug_name,
                                              c->source_debug_name};
        if (!tc_shader_set_contract(d, &desc))
            goto fail;
    }
    if (source->has_surface_producer) {
        const tc_shader_surface_producer* p = &source->surface_producer;
        const tc_shader_surface_producer_desc desc = {p->schema_version,
                                                      p->contract_id,
                                                      p->contract_version,
                                                      p->surface_type_name,
                                                      p->evaluator_entry,
                                                      p->evaluator_source,
                                                      p->source_identity,
                                                      p->fragment_inputs,
                                                      p->fragment_input_count,
                                                      p->resources,
                                                      p->resource_count};
        if (!tc_shader_set_surface_producer(d, &desc))
            goto fail;
    }
    d->version = source->version;
    return d;
fail:
    tc_log_error("tc_shader_clone: cannot copy shader '%s'", source->uuid);
    tc_shader_free_clone(d);
    return NULL;
}

tc_shader* tc_shader_edit_empty(tc_shader_handle h, uint32_t expected) {
    tc_resource_record_info info;
    if (!store || !tc_resource_store_info(store, h, &info) || !info.published || expected == UINT32_MAX)
        return NULL;
    tc_shader_storage* storage = calloc(1, sizeof(*storage));
    if (!storage) {
        tc_log_error("tc_shader_edit_empty: allocation failed");
        return NULL;
    }
    storage->target = h;
    storage->expected = expected;
    tc_shader* d = &storage->data;
    d->_edit = storage;
    d->pool_index = h.index;
    d->pool_generation = h.generation;
    d->version = expected;
    d->original_handle = tc_shader_handle_invalid();
    d->language = TC_SHADER_LANGUAGE_UNSPECIFIED;
    d->artifact_policy = TC_SHADER_ARTIFACT_OPTIONAL;
    d->program_role = TC_SHADER_PROGRAM_EXECUTABLE;
    memcpy(d->uuid, info.uuid, sizeof(d->uuid));
    return d;
}
static tc_shader* edit_from_read(tc_shader_handle h, const tc_shader* current) {
    if (!current)
        return tc_shader_edit_empty(h, 0);
    tc_shader* d = tc_shader_clone(current);
    if (d) {
        d->_edit = (tc_shader_storage*)d;
        d->_edit->target = h;
        d->_edit->expected = current->version;
    }
    return d;
}
tc_shader* tc_shader_edit_begin(tc_shader_handle h) {
    const tc_shader* current = tc_shader_read(h);
    tc_shader* d = edit_from_read(h, current);
    tc_shader_read_release(current);
    return d;
}
void tc_shader_edit_discard(tc_shader* d) {
    if (d && d->_edit)
        tc_shader_free_clone(d);
}
bool tc_shader_prepare_publication(tc_shader* d, tc_resource_publication* out, const tc_resource_snapshot** retained) {
    if (!store || !d || !d->_edit || d->_edit->expected == UINT32_MAX || !copy_metadata(d->_edit))
        return false;
    tc_shader_storage* storage = d->_edit;
    d->version = storage->expected + 1;
    d->pool_index = storage->target.index;
    d->pool_generation = storage->target.generation;
    if (d->has_contract)
        d->contract.shader = storage->target;
    if (d->has_surface_producer)
        d->surface_producer.shader = storage->target;
    d->_edit = NULL;
    *out = (tc_resource_publication){
        store, storage->target, storage->expected, d, d->name ? d->name : "", &d->_snapshot, retained};
    return true;
}
bool tc_shader_targets(const tc_shader* edit, tc_handle h, uint32_t expected) {
    return edit && edit->_edit && tc_handle_eq(edit->_edit->target, h) && edit->_edit->expected == expected;
}
void tc_shader_restore_edit(tc_shader* d) {
    d->_edit = (tc_shader_storage*)d;
}
tc_resource_publication tc_shader_validate_version(const tc_shader* data) {
    return (tc_resource_publication){store, shader_handle(data), data->version, NULL, NULL, NULL, NULL};
}

static bool publish_shader(tc_shader* d, const tc_shader* guard, const tc_resource_snapshot** held) {
    tc_resource_publication entries[2];
    if (!tc_shader_prepare_publication(d, entries, held))
        return false;
    if (guard)
        entries[1] = tc_shader_validate_version(guard);
    if (tc_resource_store_publish_batch(entries, guard ? 2 : 1))
        return true;
    tc_shader_restore_edit(d);
    return false;
}
bool tc_shader_edit_commit(tc_shader* d) {
    return publish_shader(d, NULL, NULL);
}

// An unpublished record remains readable, but even an equivalent assignment
// through it must fail. A declaration without a first publication is writable.
static bool read_for_update(tc_shader_handle h, const tc_shader** current) {
    const tc_resource_snapshot* held = NULL;
    tc_resource_record_info info;
    if (!store || !tc_resource_store_read_info(store, h, &info, &held) || !info.published) {
        tc_resource_snapshot_release(held);
        tc_log_error("tc_shader: cannot update invalid or unpublished shader (%u,%u)", h.index, h.generation);
        return false;
    }
    *current = tc_resource_snapshot_data(held);
    return true;
}

static bool commit_update(tc_shader* d) {
    if (d && tc_shader_edit_commit(d))
        return true;
    tc_shader_edit_discard(d);
    tc_log_error("tc_shader: failed to publish shader update");
    return false;
}

bool tc_shader_update_features(tc_shader_handle h, uint32_t mask, uint32_t values) {
    const tc_shader* current;
    if (!read_for_update(h, &current))
        return false;
    const uint32_t features = ((current ? current->features : 0) & ~mask) | (values & mask);
    if (current && current->features == features) {
        tc_shader_read_release(current);
        return true;
    }
    tc_shader* d = edit_from_read(h, current);
    tc_shader_read_release(current);
    if (d)
        d->features = features;
    return commit_update(d);
}

bool tc_shader_update_language(tc_shader_handle h, tc_shader_language language) {
    if (!tc_shader_language_valid(language)) {
        tc_log_error("tc_shader_update_language: invalid language %u", (unsigned)language);
        return false;
    }
    const tc_shader* current;
    if (!read_for_update(h, &current))
        return false;
    if (current && current->language == (uint32_t)language) {
        tc_shader_read_release(current);
        return false;
    }
    tc_shader* d = edit_from_read(h, current);
    tc_shader_read_release(current);
    if (d && !tc_shader_set_language(d, language)) {
        tc_shader_edit_discard(d);
        return false;
    }
    return commit_update(d);
}

bool tc_shader_update_artifact_policy(tc_shader_handle h, tc_shader_artifact_policy policy) {
    if (!tc_shader_artifact_policy_valid(policy)) {
        tc_log_error("tc_shader_update_artifact_policy: invalid policy %u", (unsigned)policy);
        return false;
    }
    const tc_shader* current;
    if (!read_for_update(h, &current))
        return false;
    if ((current ? current->artifact_policy : TC_SHADER_ARTIFACT_OPTIONAL) == (uint32_t)policy) {
        tc_shader_read_release(current);
        return false;
    }
    tc_shader* d = edit_from_read(h, current);
    tc_shader_read_release(current);
    if (d && !tc_shader_set_artifact_policy(d, policy)) {
        tc_shader_edit_discard(d);
        return false;
    }
    return commit_update(d);
}

bool tc_shader_update_material_ubo_layout(tc_shader_handle h,
                                          const tc_material_ubo_entry* entries,
                                          uint32_t count,
                                          uint32_t block_size) {
    const tc_shader* current;
    if (!read_for_update(h, &current))
        return false;
    if (tc_shader_material_ubo_matches(current, entries, count, block_size)) {
        tc_shader_read_release(current);
        return true;
    }
    tc_shader* d = edit_from_read(h, current);
    bool ok = d && tc_shader_set_material_ubo_layout(d, entries, count, block_size);
    tc_shader_read_release(current);
    if (!ok) {
        tc_shader_edit_discard(d);
        return false;
    }
    return commit_update(d);
}

bool tc_shader_update_resource_layout(tc_shader_handle h, const tc_shader_resource_binding* bindings, uint32_t count) {
    const tc_shader* current;
    if (!read_for_update(h, &current))
        return false;
    if (tc_shader_bindings_match(current, bindings, count)) {
        tc_shader_read_release(current);
        return true;
    }

    // Normalize unsorted input using the very same validation, truncation
    // and sorting as a draft. Only this small descriptor needs storage.
    tc_shader layout = {0};
    if (!tc_shader_set_resource_layout(&layout, bindings, count)) {
        tc_shader_read_release(current);
        return false;
    }
    if (count > 1 && tc_shader_bindings_match(current, layout.resource_bindings, count)) {
        tc_shader_set_resource_layout(&layout, NULL, 0);
        tc_shader_read_release(current);
        return true;
    }
    tc_shader* d = edit_from_read(h, current);
    tc_shader_read_release(current);
    if (!d) {
        tc_shader_set_resource_layout(&layout, NULL, 0);
        return false;
    }
    tc_shader_set_resource_layout(d, NULL, 0);
    d->resource_bindings = layout.resource_bindings;
    d->resource_binding_count = layout.resource_binding_count;
    d->has_resource_layout = layout.has_resource_layout;
    return commit_update(d);
}

const tc_shader* tc_shader_edit_commit_read(tc_shader* d) {
    const tc_resource_snapshot* held = NULL;
    return publish_shader(d, NULL, &held) ? tc_resource_snapshot_data(held) : NULL;
}

static tc_handle declare_shader(const char* uuid, bool exclusive) {
    tc_shader_init();
    if (!store)
        return TC_HANDLE_INVALID;
    char generated[TC_UUID_SIZE];
    if (!uuid || !*uuid) {
        do {
            registry_lock(&bootstrap_mutex);
            tc_generate_prefixed_uuid(generated, sizeof(generated), "shader", &next_uuid);
            registry_unlock(&bootstrap_mutex);
        } while (tc_shader_contains(generated));
        uuid = generated;
        exclusive = true;
    }
    return tc_resource_store_declare_named(store, uuid, NULL, exclusive);
}
tc_shader_handle tc_shader_declare(const char* uuid) {
    return declare_shader(uuid, false);
}

const tc_shader* tc_shader_edit_commit_detached(tc_shader* d) {
    if (!d || !d->_edit)
        return NULL;
    tc_handle temp = declare_shader(NULL, true);
    if (tc_handle_is_invalid(temp))
        return NULL;
    const tc_handle saved = d->_edit->target;
    const uint32_t expected = d->_edit->expected;
    // Preserve the artifact UUID, but allocate a fresh GPU cache identity.
    d->_edit->target = temp;
    d->_edit->expected = 0;
    const tc_shader* result = tc_shader_edit_commit_read(d);
    if (!result) {
        d->_edit->target = saved;
        d->_edit->expected = expected;
    }
    tc_shader_release_handle(temp);
    return result;
}
const tc_shader* tc_shader_edit_commit_variant(tc_shader* d, const tc_shader* source) {
    if (!source || !source->_snapshot)
        return NULL;
    tc_resource_record_info current;
    if (!store || !tc_resource_store_info(store, shader_handle(source), &current) || !current.published ||
        current.version != source->version)
        return tc_shader_edit_commit_detached(d);
    // Revalidate under the publication lock even if the quick check passed.
    const tc_resource_snapshot* held = NULL;
    if (publish_shader(d, source, &held))
        return tc_resource_snapshot_data(held);
    return tc_shader_edit_commit_detached(d);
}
static tc_shader_handle create_shader(const char* uuid, bool exclusive) {
    tc_handle h = declare_shader(uuid, exclusive);
    if (tc_handle_is_invalid(h) || tc_shader_version(h))
        return h;
    tc_shader* blank = tc_shader_edit_empty(h, 0);
    if (!tc_shader_edit_commit(blank)) {
        tc_shader_edit_discard(blank);
        if (!tc_shader_version(h)) {
            tc_shader_release_handle(h);
            return TC_HANDLE_INVALID;
        }
    }
    return h;
}
tc_shader_handle tc_shader_create(const char* uuid) {
    return create_shader(uuid, true);
}
tc_shader_handle tc_shader_get_or_create(const char* uuid) {
    return create_shader(uuid, false);
}

bool tc_shader_set_sources(tc_shader* shader,
                           const char* vertex_source,
                           const char* fragment_source,
                           const char* geometry_source,
                           const char* name,
                           const char* source_path) {
    const tc_shader_source_desc desc = {
        vertex_source, fragment_source, geometry_source, name, source_path, NULL, NULL, NULL};
    return tc_shader_set_sources_desc(shader, &desc);
}

bool tc_shader_set_sources_desc(tc_shader* shader, const tc_shader_source_desc* desc) {
    if (!shader || !desc)
        return false;
    if (!tc_shader_language_valid((tc_shader_language)shader->language)) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_set_sources_desc: shader '%s' has no explicit source language",
               shader->name ? shader->name : shader->uuid);
        return false;
    }

    const char* ve = (desc->vertex_entry && desc->vertex_entry[0]) ? desc->vertex_entry : "main";
    const char* fe = (desc->fragment_entry && desc->fragment_entry[0]) ? desc->fragment_entry : "main";
    const char* ge = (desc->geometry_entry && desc->geometry_entry[0]) ? desc->geometry_entry : "main";

    // Compute new hash to check if sources actually changed
    char new_hash[TC_SHADER_HASH_LEN];
    tc_shader_compute_extended_identity_hash(
        desc, (tc_shader_language)shader->language, (tc_shader_artifact_policy)shader->artifact_policy, NULL, new_hash);

    // Check if sources are the same (by hash)
    if (shader->source_hash[0] != '\0' && strcmp(shader->source_hash, new_hash) == 0) {
        return false; // No change
    }

    // The descriptor may point into the same private shader. Copy and
    // validate all inputs before freeing any previous storage.
    tc_shader next = {0};
    next.vertex_source = dup_string(desc->vertex_source);
    next.fragment_source = dup_string(desc->fragment_source);
    next.geometry_source = dup_string(desc->geometry_source);
    next.vertex_entry = dup_string(ve);
    next.fragment_entry = dup_string(fe);
    next.geometry_entry = dup_string(ge);
    next.name = desc->name && *desc->name ? tc_intern_string(desc->name) : shader->name;
    next.source_path =
        desc->source_path && *desc->source_path ? tc_intern_string(desc->source_path) : shader->source_path;
    if ((desc->vertex_source && *desc->vertex_source && !next.vertex_source) ||
        (desc->fragment_source && *desc->fragment_source && !next.fragment_source) ||
        (desc->geometry_source && *desc->geometry_source && !next.geometry_source) || !next.vertex_entry ||
        !next.fragment_entry || !next.geometry_entry || (desc->name && *desc->name && !next.name) ||
        (desc->source_path && *desc->source_path && !next.source_path)) {
        tc_log_error("tc_shader_set_sources_desc: source allocation failed");
        shader_free_data(&next);
        return false;
    }
    shader_free_data(shader);
    shader->vertex_source = next.vertex_source;
    shader->fragment_source = next.fragment_source;
    shader->geometry_source = next.geometry_source;
    shader->vertex_entry = next.vertex_entry;
    shader->fragment_entry = next.fragment_entry;
    shader->geometry_entry = next.geometry_entry;
    shader->name = next.name;
    shader->source_path = next.source_path;
    memcpy(shader->source_hash, new_hash, TC_SHADER_HASH_LEN);
    shader->version++;
    return true;
}

bool tc_shader_edit_set_desc(tc_shader* d, const tc_shader_create_desc* desc) {
    if (!d || !d->_edit || !desc || !desc->sources.fragment_source || !tc_shader_language_valid(desc->language) ||
        !tc_shader_artifact_policy_valid(desc->artifact_policy)) {
        tc_log_error("tc_shader_edit_set_desc: missing shader, fragment source, language or policy");
        return false;
    }
    // Build separately so descriptors may safely refer into the old draft.
    tc_shader next = {0};
    next.pool_index = d->pool_index;
    next.pool_generation = d->pool_generation;
    next.language = desc->language;
    next.artifact_policy = desc->artifact_policy;
    next.original_handle = tc_shader_handle_invalid();
    next.program_role = TC_SHADER_PROGRAM_EXECUTABLE;
    next._edit = d->_edit;
    memcpy(next.uuid, d->uuid, sizeof(next.uuid));
    if (!tc_shader_set_sources_desc(&next, &desc->sources) ||
        !tc_shader_set_surface_producer(&next, desc->surface_producer) ||
        !tc_shader_set_contract(&next, desc->declared_contract)) {
        shader_free_data(&next);
        return false;
    }
    shader_free_data(d);
    *d = next;
    return true;
}

static bool same_shader_sources(const tc_shader* d, const tc_shader_create_desc* desc, const char* hash) {
    return d && !desc->declared_contract && !strcmp(hash, d->source_hash) &&
           (!desc->sources.name || !strcmp(desc->sources.name, d->name ? d->name : "")) &&
           (!desc->sources.source_path || !strcmp(desc->sources.source_path, d->source_path ? d->source_path : ""));
}
tc_shader_handle tc_shader_from_sources_desc(const tc_shader_create_desc* desc) {
    if (!desc || !desc->sources.fragment_source || !tc_shader_language_valid(desc->language) ||
        !tc_shader_artifact_policy_valid(desc->artifact_policy)) {
        tc_log_error("tc_shader_from_sources_desc: invalid source, language or artifact policy");
        return TC_HANDLE_INVALID;
    }
    char hash[TC_SHADER_HASH_LEN];
    tc_shader_compute_extended_identity_hash(
        &desc->sources, desc->language, desc->artifact_policy, desc->surface_producer, hash);
    const bool named = desc->uuid && *desc->uuid;
    tc_handle h = TC_HANDLE_INVALID;
    if (!named && !desc->declared_contract) {
        h = tc_shader_find_by_hash(hash);
        if (tc_shader_acquire(h)) {
            const tc_shader* existing = tc_shader_read(h);
            const bool match = existing && !strcmp(existing->source_hash, hash);
            tc_shader_read_release(existing);
            if (match)
                return h;
            tc_shader_release_handle(h);
        }
    }
    h = declare_shader(desc->uuid, false);
    if (tc_handle_is_invalid(h))
        return h;
    const tc_shader* current = tc_shader_read(h);
    const uint32_t expected = current ? current->version : 0;
    const bool same = same_shader_sources(current, desc, hash);
    tc_shader_read_release(current);
    if (same)
        return h;
    tc_shader* d = tc_shader_edit_empty(h, expected);
    if (d && tc_shader_edit_set_desc(d, desc)) {
        if (tc_shader_edit_commit(d))
            return h;
        // Two users can populate one newly declared built-in. A matching
        // first publication already satisfies this request, without retrying
        // a write against a newer CPU version.
        if (!expected && named && tc_handle_eq(tc_shader_find(desc->uuid), h)) {
            const tc_shader* winner = tc_shader_read(h);
            const bool match = same_shader_sources(winner, desc, hash);
            tc_shader_read_release(winner);
            if (match) {
                tc_shader_edit_discard(d);
                return h;
            }
        }
    }
    tc_shader_edit_discard(d);
    tc_shader_release_handle(h);
    return TC_HANDLE_INVALID;
}

tc_shader_handle tc_shader_register_static_uuid_ex(const char* vertex_source,
                                                   const char* fragment_source,
                                                   const char* geometry_source,
                                                   const char* name,
                                                   const char* uuid,
                                                   tc_shader_language language,
                                                   tc_shader_artifact_policy artifact_policy) {
    if (!uuid || uuid[0] == '\0') {
        tc_log(TC_LOG_ERROR, "tc_shader_register_static_uuid_ex: uuid required");
        return tc_shader_handle_invalid();
    }

    const tc_shader_create_desc desc = {{vertex_source,
                                         fragment_source,
                                         geometry_source,
                                         name,
                                         /*source_path=*/NULL,
                                         NULL,
                                         NULL,
                                         NULL},
                                        uuid,
                                        language,
                                        artifact_policy,
                                        NULL,
                                        NULL};
    return tc_shader_register_static_desc(&desc);
}
tc_shader_handle tc_shader_register_static_desc(const tc_shader_create_desc* desc) {
    if (!desc || !desc->uuid || !*desc->uuid) {
        tc_log_error("tc_shader_register_static_desc: descriptor with UUID required");
        return TC_HANDLE_INVALID;
    }
    tc_handle h = tc_shader_from_sources_desc(desc);
    if (tc_handle_is_invalid(h))
        return h;
    bool ok = tc_shader_retain_static(h);
    tc_shader_release_handle(h);
    return ok ? h : TC_HANDLE_INVALID;
}
bool tc_shader_retain_static(tc_shader_handle h) {
    return store && tc_resource_store_pin(store, h);
}
bool tc_shader_destroy(tc_shader_handle h) {
    return store && tc_resource_store_destroy_pinned(store, h);
}

bool tc_shader_set_language(tc_shader* shader, tc_shader_language language) {
    if (!shader) {
        tc_log(TC_LOG_ERROR, "tc_shader_set_language: shader is NULL");
        return false;
    }
    if (!tc_shader_language_valid(language)) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_set_language: invalid shader language %u for '%s'",
               (unsigned)language,
               shader->name ? shader->name : shader->uuid);
        return false;
    }
    if (shader->language == (uint32_t)language) {
        return false;
    }

    shader->language = (uint32_t)language;
    tc_shader_update_hash(shader);
    shader->version++;
    return true;
}

tc_shader_language tc_shader_get_language(const tc_shader* shader) {
    if (!shader || !tc_shader_language_valid((tc_shader_language)shader->language)) {
        return TC_SHADER_LANGUAGE_UNSPECIFIED;
    }
    return (tc_shader_language)shader->language;
}

bool tc_shader_set_artifact_policy(tc_shader* shader, tc_shader_artifact_policy policy) {
    if (!shader) {
        tc_log(TC_LOG_ERROR, "tc_shader_set_artifact_policy: shader is NULL");
        return false;
    }
    if (!tc_shader_artifact_policy_valid(policy)) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_set_artifact_policy: invalid artifact policy %u for '%s'",
               (unsigned)policy,
               shader->name ? shader->name : shader->uuid);
        return false;
    }
    if (shader->artifact_policy == (uint32_t)policy) {
        return false;
    }

    shader->artifact_policy = (uint32_t)policy;
    tc_shader_update_hash(shader);
    shader->version++;
    return true;
}

tc_shader_artifact_policy tc_shader_get_artifact_policy(const tc_shader* shader) {
    if (!shader || !tc_shader_artifact_policy_valid((tc_shader_artifact_policy)shader->artifact_policy)) {
        return TC_SHADER_ARTIFACT_OPTIONAL;
    }
    return (tc_shader_artifact_policy)shader->artifact_policy;
}

void tc_shader_set_variant_info(tc_shader* d, tc_shader_handle original, tc_shader_variant_op op) {
    const tc_shader* source = tc_shader_read(original);
    if (!source) {
        tc_log_warn("tc_shader_set_variant_info: invalid original handle");
        return;
    }
    tc_shader_set_variant_from_read(d, source, op);
    tc_shader_read_release(source);
}
void tc_shader_set_variant_from_read(tc_shader* shader, const tc_shader* orig, tc_shader_variant_op op) {
    if (!shader || !orig)
        return;
    tc_shader_handle original = shader_handle(orig);
    const uint32_t version = orig->version;
    const tc_shader_language language = tc_shader_get_language(orig);
    const tc_shader_artifact_policy original_policy = tc_shader_get_artifact_policy(orig);

    const tc_shader_artifact_policy current_policy = tc_shader_get_artifact_policy(shader);

    shader->is_variant = 1;
    shader->variant_op = (uint8_t)op;
    shader->original_handle = original;
    shader->original_version = version;
    tc_shader_set_language(shader, language);
    tc_shader_set_artifact_policy(shader,
                                  current_policy == TC_SHADER_ARTIFACT_REQUIRED ||
                                          original_policy == TC_SHADER_ARTIFACT_REQUIRED
                                      ? TC_SHADER_ARTIFACT_REQUIRED
                                      : TC_SHADER_ARTIFACT_OPTIONAL);
}

bool tc_shader_variant_is_stale(tc_shader_handle h) {
    const tc_shader* d = tc_shader_read(h);
    bool stale = d && d->is_variant && tc_shader_version(d->original_handle) != d->original_version;
    tc_shader_read_release(d);
    return stale;
}
void tc_shader_make_variant_uuid(char* out_uuid, size_t out_size, const char* base_uuid, tc_shader_variant_op op) {
    if (!out_uuid || out_size == 0) {
        return;
    }

    uint64_t hash = 0xcbf29ce484222325ULL;
    hash = fnv1a_string(base_uuid ? base_uuid : "", hash);
    hash = fnv1a_string("::variant::", hash);

    char op_buf[16];
    snprintf(op_buf, sizeof(op_buf), "%u", (unsigned)op);
    hash = fnv1a_string(op_buf, hash);

    snprintf(out_uuid, out_size, "shv_%016llx", (unsigned long long)hash);
}

// ============================================================================
// Iteration
// ============================================================================

void tc_shader_foreach(tc_shader_iter_fn callback, void* context) {
    if (!store || !callback)
        return;
    size_t n = 0;
    tc_handle* handles = tc_resource_store_handles(store, &n);
    for (size_t i = 0; i < n; ++i) {
        const tc_shader* d = tc_shader_read(handles[i]);
        if (!d)
            continue;
        bool more = callback(handles[i], d, context);
        tc_shader_read_release(d);
        if (!more)
            break;
    }
    tc_resource_store_free_handles(handles);
}
tc_shader_handle tc_shader_find_by_hash(const char* hash) {
    if (!store || !hash || !*hash)
        return TC_HANDLE_INVALID;
    size_t n = 0;
    tc_handle* handles = tc_resource_store_handles(store, &n);
    tc_handle match = TC_HANDLE_INVALID;
    for (size_t i = 0; i < n; ++i) {
        tc_resource_record_info info;
        const tc_resource_snapshot* held;
        if (!tc_resource_store_read_info(store, handles[i], &info, &held))
            continue;
        const tc_shader* d = tc_resource_snapshot_data(held);
        if (info.published && d && !strcmp(d->source_hash, hash))
            match = handles[i];
        tc_resource_snapshot_release(held);
        if (!tc_handle_is_invalid(match))
            break;
    }
    tc_resource_store_free_handles(handles);
    return match;
}

typedef struct {
    tc_shader_info* infos;
    size_t count;
} shader_info_collector;

static bool collect_shader_info(tc_shader_handle h, const tc_shader* shader, void* user_data) {
    shader_info_collector* collector = (shader_info_collector*)user_data;

    tc_shader_info* info = &collector->infos[collector->count++];
    info->handle = h;
    strncpy(info->uuid, shader->uuid, sizeof(info->uuid) - 1);
    info->uuid[sizeof(info->uuid) - 1] = '\0';
    strncpy(info->source_hash, shader->source_hash, sizeof(info->source_hash) - 1);
    info->source_hash[sizeof(info->source_hash) - 1] = '\0';
    info->name = shader->name ? tc_intern_string(shader->name) : NULL;
    info->source_path = shader->source_path ? tc_intern_string(shader->source_path) : NULL;
    info->ref_count = tc_shader_owner_count(h);
    info->version = shader->version;
    info->features = shader->features;
    info->language = shader->language;
    info->artifact_policy = shader->artifact_policy;
    info->source_size = tc_shader_source_size(shader);
    info->is_variant = shader->is_variant;
    info->variant_op = shader->variant_op;
    info->has_geometry = tc_shader_has_geometry(shader);

    return true;
}

tc_shader_info* tc_shader_get_all_info(size_t* count) {
    if (!count)
        return NULL;
    *count = 0;
    if (!store)
        return NULL;
    size_t n = 0;
    tc_handle* handles = tc_resource_store_handles(store, &n);
    tc_shader_info* infos = n ? calloc(n, sizeof(*infos)) : NULL;
    shader_info_collector collector = {infos, 0};
    if (n && !infos)
        tc_log_error("tc_shader_get_all_info: allocation failed");
    for (size_t i = 0; infos && i < n; ++i) {
        const tc_shader* d = tc_shader_read(handles[i]);
        if (d)
            collect_shader_info(handles[i], d, &collector);
        tc_shader_read_release(d);
    }
    tc_resource_store_free_handles(handles);
    *count = collector.count;
    return infos;
}

static void tc_shader_contract_free_contents(tc_shader_contract* contract) {
    if (!contract)
        return;

    free(contract->vertex_inputs);
    contract->vertex_inputs = NULL;
    contract->vertex_input_count = 0;

    if (contract->resources) {
        tc_shader_free_resource_requirement_array(contract->resources, contract->resource_count);
        contract->resources = NULL;
    }
    contract->resource_count = 0;

    free(contract->debug_name);
    contract->debug_name = NULL;
    free(contract->source_debug_name);
    contract->source_debug_name = NULL;

    contract->schema_version = 0;
    contract->source_kind = TC_SHADER_CONTRACT_SOURCE_UNKNOWN;
    contract->shader = tc_shader_handle_invalid();
}

void tc_shader_clear_contract(tc_shader* shader) {
    if (!shader)
        return;

    tc_shader_contract_free_contents(&shader->contract);
    shader->has_contract = 0;
}

static bool tc_shader_copy_resource_requirements(tc_shader_resource_requirement** out,
                                                 const tc_shader_resource_requirement* resources,
                                                 uint32_t count) {
    *out = NULL;
    if (count == 0) {
        return true;
    }
    if (!resources) {
        tc_log(TC_LOG_ERROR, "tc_shader: resource_count=%u but resources is NULL", count);
        return false;
    }

    tc_shader_resource_requirement* copy =
        (tc_shader_resource_requirement*)calloc(count, sizeof(tc_shader_resource_requirement));
    if (!copy) {
        tc_log(TC_LOG_ERROR, "tc_shader: resource requirement allocation failed (%u entries)", count);
        return false;
    }

    for (uint32_t i = 0; i < count; ++i) {
        copy[i] = resources[i];
        copy[i].name[TC_SHADER_RESOURCE_NAME_MAX - 1] = '\0';
        copy[i].fields = NULL;
        if (resources[i].field_count > 0 && resources[i].fields) {
            const size_t field_bytes = (size_t)resources[i].field_count * sizeof(tc_shader_resource_field);
            copy[i].fields = (tc_shader_resource_field*)malloc(field_bytes);
            if (!copy[i].fields) {
                tc_log(TC_LOG_ERROR,
                       "tc_shader: resource field allocation failed for '%s' (%u fields)",
                       copy[i].name,
                       resources[i].field_count);
                tc_shader_free_resource_requirement_array(copy, count);
                return false;
            }
            memcpy(copy[i].fields, resources[i].fields, field_bytes);
            for (uint32_t f = 0; f < resources[i].field_count; ++f) {
                copy[i].fields[f].name[TC_SHADER_RESOURCE_NAME_MAX - 1] = '\0';
                copy[i].fields[f].type[TC_MATERIAL_UBO_TYPE_MAX - 1] = '\0';
            }
        } else {
            copy[i].field_count = 0;
        }
    }

    for (uint32_t i = 0; i < count; ++i) {
        for (uint32_t j = i + 1u; j < count; ++j) {
            const tc_shader_resource_requirement* a = &copy[i];
            const tc_shader_resource_requirement* b = &copy[j];
            if (strncmp(a->name, b->name, TC_SHADER_RESOURCE_NAME_MAX) == 0) {
                if (a->kind != b->kind || a->scope != b->scope || a->stage_mask != b->stage_mask ||
                    a->size != b->size || a->element_stride != b->element_stride) {
                    tc_log(TC_LOG_ERROR, "tc_shader: conflicting requirements for resource '%s'", a->name);
                    tc_shader_free_resource_requirement_array(copy, count);
                    return false;
                }
            }
        }
    }

    if (count > 1) {
        qsort(copy, count, sizeof(tc_shader_resource_requirement), tc_shader_resource_requirement_compare);
    }

    *out = copy;
    return true;
}

bool tc_shader_set_contract(tc_shader* shader, const tc_shader_contract_desc* desc) {
    if (!shader) {
        tc_log(TC_LOG_ERROR, "tc_shader_set_contract called with NULL shader");
        return false;
    }
    if (!desc) {
        tc_shader_clear_contract(shader);
        return true;
    }

    const uint32_t schema_version = desc->schema_version ? desc->schema_version : TC_SHADER_CONTRACT_SCHEMA_VERSION;
    if (schema_version != TC_SHADER_CONTRACT_SCHEMA_VERSION) {
        tc_log(TC_LOG_ERROR, "tc_shader_set_contract: unsupported schema version %u", schema_version);
        return false;
    }
    if (desc->vertex_input_count > 0 && !desc->vertex_inputs) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_set_contract: vertex_input_count=%u but vertex_inputs is NULL",
               desc->vertex_input_count);
        return false;
    }

    tc_shader_contract next;
    memset(&next, 0, sizeof(next));
    next.schema_version = schema_version;
    next.source_kind = desc->source_kind;
    next.shader.index = shader->pool_index;
    next.shader.generation = shader->pool_generation;

    if (desc->vertex_input_count > 0) {
        const size_t bytes = (size_t)desc->vertex_input_count * sizeof(tc_shader_contract_vertex_input);
        next.vertex_inputs = (tc_shader_contract_vertex_input*)malloc(bytes);
        if (!next.vertex_inputs) {
            tc_log(TC_LOG_ERROR,
                   "tc_shader_set_contract: vertex input allocation failed (%u entries)",
                   desc->vertex_input_count);
            return false;
        }
        memcpy(next.vertex_inputs, desc->vertex_inputs, bytes);
        for (uint32_t i = 0; i < desc->vertex_input_count; ++i) {
            next.vertex_inputs[i].semantic[TC_SHADER_RESOURCE_NAME_MAX - 1] = '\0';
        }
        next.vertex_input_count = desc->vertex_input_count;
    }

    if (!tc_shader_copy_resource_requirements(&next.resources, desc->resources, desc->resource_count)) {
        tc_shader_contract_free_contents(&next);
        return false;
    }
    next.resource_count = desc->resource_count;

    next.debug_name = dup_string(desc->debug_name);
    if (desc->debug_name && desc->debug_name[0] != '\0' && !next.debug_name) {
        tc_log(TC_LOG_ERROR, "tc_shader_set_contract: debug_name allocation failed");
        tc_shader_contract_free_contents(&next);
        return false;
    }
    next.source_debug_name = dup_string(desc->source_debug_name);
    if (desc->source_debug_name && desc->source_debug_name[0] != '\0' && !next.source_debug_name) {
        tc_log(TC_LOG_ERROR, "tc_shader_set_contract: source_debug_name allocation failed");
        tc_shader_contract_free_contents(&next);
        return false;
    }

    tc_shader_clear_contract(shader);
    shader->contract = next;
    shader->has_contract = 1;
    return true;
}

bool tc_shader_has_contract(const tc_shader* shader) {
    return shader && shader->has_contract != 0;
}

bool tc_shader_get_contract_view(const tc_shader* shader, tc_shader_contract_view* out) {
    if (!out) {
        tc_log(TC_LOG_ERROR, "tc_shader_get_contract_view called with NULL out");
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (!shader || !tc_shader_has_contract(shader)) {
        return false;
    }

    out->schema_version = shader->contract.schema_version;
    out->source_kind = shader->contract.source_kind;
    out->shader = shader->contract.shader;
    out->vertex_inputs = shader->contract.vertex_inputs;
    out->vertex_input_count = shader->contract.vertex_input_count;
    out->resources = shader->contract.resources;
    out->resource_count = shader->contract.resource_count;
    out->debug_name = shader->contract.debug_name;
    out->source_debug_name = shader->contract.source_debug_name;
    return true;
}

// ============================================================================
// Material surface producer authoring metadata
// ============================================================================

static void tc_shader_surface_producer_free_contents(tc_shader_surface_producer* producer) {
    if (!producer)
        return;

    free(producer->contract_id);
    free(producer->surface_type_name);
    free(producer->evaluator_entry);
    free(producer->evaluator_source);
    free(producer->source_identity);
    free(producer->fragment_inputs);
    if (producer->resources) {
        tc_shader_free_resource_requirement_array(producer->resources, producer->resource_count);
    }
    memset(producer, 0, sizeof(*producer));
    producer->shader = tc_shader_handle_invalid();
}

static bool tc_shader_surface_producer_desc_valid(const tc_shader_surface_producer_desc* desc) {
    if (!desc)
        return true;
    const uint32_t schema_version =
        desc->schema_version ? desc->schema_version : TC_SHADER_SURFACE_PRODUCER_SCHEMA_VERSION;
    if (schema_version != TC_SHADER_SURFACE_PRODUCER_SCHEMA_VERSION) {
        tc_log(TC_LOG_ERROR, "tc_shader_set_surface_producer: unsupported schema version %u", schema_version);
        return false;
    }
    if (!desc->contract_id || !desc->contract_id[0] || desc->contract_version == 0 || !desc->surface_type_name ||
        !desc->surface_type_name[0] || !desc->evaluator_entry || !desc->evaluator_entry[0] || !desc->evaluator_source ||
        !desc->evaluator_source[0] || !desc->source_identity || !desc->source_identity[0]) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_set_surface_producer: contract id/version, surface type, "
               "evaluator entry/source and source identity are required");
        return false;
    }
    if (desc->fragment_input_count > 0 && !desc->fragment_inputs) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_set_surface_producer: fragment_input_count=%u but inputs are NULL",
               desc->fragment_input_count);
        return false;
    }
    if (desc->resource_count > 0 && !desc->resources) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_set_surface_producer: resource_count=%u but resources are NULL",
               desc->resource_count);
        return false;
    }
    for (uint32_t i = 0; i < desc->fragment_input_count; ++i) {
        if (!desc->fragment_inputs[i].semantic[0] ||
            desc->fragment_inputs[i].type == TC_SHADER_CONTRACT_VALUE_UNKNOWN) {
            tc_log(TC_LOG_ERROR, "tc_shader_set_surface_producer: fragment input %u is invalid", i);
            return false;
        }
        for (uint32_t j = i + 1u; j < desc->fragment_input_count; ++j) {
            if (strncmp(desc->fragment_inputs[i].semantic,
                        desc->fragment_inputs[j].semantic,
                        TC_SHADER_RESOURCE_NAME_MAX) == 0) {
                tc_log(TC_LOG_ERROR,
                       "tc_shader_set_surface_producer: duplicate fragment input '%s'",
                       desc->fragment_inputs[i].semantic);
                return false;
            }
        }
    }
    return true;
}

bool tc_shader_set_surface_producer(tc_shader* shader, const tc_shader_surface_producer_desc* desc) {
    if (!shader) {
        tc_log(TC_LOG_ERROR, "tc_shader_set_surface_producer called with NULL shader");
        return false;
    }
    if (!desc) {
        tc_shader_clear_surface_producer(shader);
        return true;
    }
    if (!tc_shader_surface_producer_desc_valid(desc)) {
        return false;
    }
    if (!shader->fragment_source || strcmp(shader->fragment_source, desc->evaluator_source) != 0 ||
        !shader->fragment_entry || strcmp(shader->fragment_entry, desc->evaluator_entry) != 0) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_set_surface_producer: evaluator source/entry for '%s@%u' "
               "must match the shader's fragment authoring program",
               desc->contract_id,
               desc->contract_version);
        return false;
    }

    tc_shader_surface_producer next;
    memset(&next, 0, sizeof(next));
    next.schema_version = desc->schema_version ? desc->schema_version : TC_SHADER_SURFACE_PRODUCER_SCHEMA_VERSION;
    next.shader.index = shader->pool_index;
    next.shader.generation = shader->pool_generation;
    next.contract_version = desc->contract_version;
    next.contract_id = dup_string(desc->contract_id);
    next.surface_type_name = dup_string(desc->surface_type_name);
    next.evaluator_entry = dup_string(desc->evaluator_entry);
    next.evaluator_source = dup_string(desc->evaluator_source);
    next.source_identity = dup_string(desc->source_identity);
    if (!next.contract_id || !next.surface_type_name || !next.evaluator_entry || !next.evaluator_source ||
        !next.source_identity) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_set_surface_producer: string allocation failed for '%s@%u'",
               desc->contract_id,
               desc->contract_version);
        tc_shader_surface_producer_free_contents(&next);
        return false;
    }

    if (desc->fragment_input_count > 0) {
        const size_t bytes = (size_t)desc->fragment_input_count * sizeof(tc_shader_fragment_input);
        next.fragment_inputs = (tc_shader_fragment_input*)malloc(bytes);
        if (!next.fragment_inputs) {
            tc_log(TC_LOG_ERROR, "tc_shader_set_surface_producer: fragment input allocation failed");
            tc_shader_surface_producer_free_contents(&next);
            return false;
        }
        memcpy(next.fragment_inputs, desc->fragment_inputs, bytes);
        next.fragment_input_count = desc->fragment_input_count;
        for (uint32_t i = 0; i < next.fragment_input_count; ++i) {
            next.fragment_inputs[i].semantic[TC_SHADER_RESOURCE_NAME_MAX - 1] = '\0';
        }
    }

    if (!tc_shader_copy_resource_requirements(&next.resources, desc->resources, desc->resource_count)) {
        tc_shader_surface_producer_free_contents(&next);
        return false;
    }
    next.resource_count = desc->resource_count;

    tc_shader_surface_producer_free_contents(&shader->surface_producer);
    shader->surface_producer = next;
    shader->has_surface_producer = 1;
    shader->program_role = TC_SHADER_PROGRAM_SURFACE_PRODUCER;
    tc_shader_update_hash(shader);
    shader->version++;
    return true;
}

void tc_shader_clear_surface_producer(tc_shader* shader) {
    if (!shader || !shader->has_surface_producer)
        return;

    tc_shader_surface_producer_free_contents(&shader->surface_producer);
    shader->has_surface_producer = 0;
    shader->program_role = TC_SHADER_PROGRAM_EXECUTABLE;
    tc_shader_update_hash(shader);
    shader->version++;
}

bool tc_shader_has_surface_producer(const tc_shader* shader) {
    return shader && shader->has_surface_producer != 0;
}

bool tc_shader_get_surface_producer_view(const tc_shader* shader, tc_shader_surface_producer_view* out) {
    if (!out) {
        tc_log(TC_LOG_ERROR, "tc_shader_get_surface_producer_view called with NULL out");
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (!shader || !tc_shader_has_surface_producer(shader)) {
        return false;
    }

    out->schema_version = shader->surface_producer.schema_version;
    out->shader = shader->surface_producer.shader;
    out->contract_id = shader->surface_producer.contract_id;
    out->contract_version = shader->surface_producer.contract_version;
    out->surface_type_name = shader->surface_producer.surface_type_name;
    out->evaluator_entry = shader->surface_producer.evaluator_entry;
    out->evaluator_source = shader->surface_producer.evaluator_source;
    out->source_identity = shader->surface_producer.source_identity;
    out->fragment_inputs = shader->surface_producer.fragment_inputs;
    out->fragment_input_count = shader->surface_producer.fragment_input_count;
    out->resources = shader->surface_producer.resources;
    out->resource_count = shader->surface_producer.resource_count;
    return true;
}

tc_shader_program_role tc_shader_get_program_role(const tc_shader* shader) {
    if (!shader || shader->program_role != TC_SHADER_PROGRAM_SURFACE_PRODUCER) {
        return TC_SHADER_PROGRAM_EXECUTABLE;
    }
    return TC_SHADER_PROGRAM_SURFACE_PRODUCER;
}

bool tc_shader_is_executable(const tc_shader* shader) {
    return shader && tc_shader_get_program_role(shader) == TC_SHADER_PROGRAM_EXECUTABLE;
}

bool tc_shader_require_executable(const tc_shader* shader, const char* operation) {
    if (!shader) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_require_executable: %s received NULL shader",
               operation && operation[0] ? operation : "operation");
        return false;
    }
    if (tc_shader_is_executable(shader)) {
        return true;
    }

    tc_shader_surface_producer_view producer;
    memset(&producer, 0, sizeof(producer));
    tc_shader_get_surface_producer_view(shader, &producer);
    tc_log(TC_LOG_ERROR,
           "%s rejected evaluator-only surface producer '%s@%u' entry '%s'; "
           "assemble it with an executable pass consumer first",
           operation && operation[0] ? operation : "shader operation",
           producer.contract_id ? producer.contract_id : "<unknown>",
           producer.contract_version,
           producer.evaluator_entry ? producer.evaluator_entry : "<unknown>");
    return false;
}

bool tc_shader_sync_reflected_contract_resources(tc_shader* shader) {
    if (!shader) {
        tc_log(TC_LOG_ERROR, "tc_shader_sync_reflected_contract_resources called with NULL shader");
        return false;
    }
    if (!tc_shader_has_resource_layout(shader)) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_sync_reflected_contract_resources: shader '%s' has no known resource layout",
               shader->name ? shader->name : shader->uuid);
        return false;
    }

    tc_shader_contract_view existing;
    const bool has_existing = tc_shader_get_contract_view(shader, &existing);
    if (has_existing && existing.source_kind != TC_SHADER_CONTRACT_SOURCE_DECLARED &&
        existing.source_kind != TC_SHADER_CONTRACT_SOURCE_REFLECTION) {
        return true;
    }

    const uint32_t binding_count = shader->resource_binding_count;
    tc_shader_resource_requirement* requirements = NULL;
    if (binding_count > 0) {
        requirements = (tc_shader_resource_requirement*)calloc(binding_count, sizeof(tc_shader_resource_requirement));
        if (!requirements) {
            tc_log(TC_LOG_ERROR,
                   "tc_shader_sync_reflected_contract_resources: allocation failed (%u entries)",
                   binding_count);
            return false;
        }
    }

    uint32_t requirement_count = 0;
    for (uint32_t i = 0; i < binding_count; ++i) {
        const tc_shader_resource_binding* binding = &shader->resource_bindings[i];
        if (binding->name[0] == '\0' || binding->kind == TC_SHADER_RESOURCE_NONE ||
            binding->stage_mask == TC_SHADER_STAGE_NONE) {
            continue;
        }

        tc_shader_resource_requirement* requirement = &requirements[requirement_count++];
        snprintf(requirement->name, sizeof(requirement->name), "%s", binding->name);
        requirement->kind = binding->kind;
        requirement->scope = binding->scope;
        requirement->stage_mask = binding->stage_mask;
        requirement->size = binding->size;
        requirement->element_stride = 0;
        requirement->fields = binding->fields;
        requirement->field_count = binding->field_count;
    }

    tc_shader_contract_desc desc;
    memset(&desc, 0, sizeof(desc));
    desc.schema_version = TC_SHADER_CONTRACT_SCHEMA_VERSION;
    desc.source_kind = has_existing ? existing.source_kind : TC_SHADER_CONTRACT_SOURCE_REFLECTION;
    desc.vertex_inputs = has_existing ? existing.vertex_inputs : NULL;
    desc.vertex_input_count = has_existing ? existing.vertex_input_count : 0;
    desc.resources = requirements;
    desc.resource_count = requirement_count;
    desc.debug_name =
        has_existing && existing.debug_name ? existing.debug_name : (shader->name ? shader->name : shader->uuid);
    desc.source_debug_name =
        has_existing && existing.source_debug_name ? existing.source_debug_name : "compiler resource layout reflection";

    const bool result = tc_shader_set_contract(shader, &desc);
    free(requirements);
    if (!result) {
        tc_log(TC_LOG_ERROR,
               "tc_shader_sync_reflected_contract_resources: failed for shader '%s'",
               shader->name ? shader->name : shader->uuid);
    }
    return result;
}

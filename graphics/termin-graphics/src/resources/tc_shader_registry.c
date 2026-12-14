// tc_shader_registry.c - Shader registry with pool + hash table and variant support
#include "tgfx/resources/tc_shader_registry.h"
#include "tc_dependency_registry_internal.h"
#include "tc_shader_resource_layout_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>
#include <tcbase/tc_pool.h>
#include <tcbase/tc_registry_utils.h>
#include <tcbase/tc_resource.h>
#include <tcbase/tc_resource_map.h>
#include <tcbase/tc_string.h>

// ============================================================================
// Global state
// ============================================================================

static dependency_registry shaders = DEPENDENCY_REGISTRY_INIT;
static tc_resource_map* g_shader_hash_to_index;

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

static void shader_remove_hash_mapping_locked(tc_shader* shader) {
    if (shader && shader->source_hash[0] != '\0') {
        void* mapped = tc_resource_map_get(g_shader_hash_to_index, shader->source_hash);
        if (tc_has_index(mapped) && tc_unpack_index(mapped) == shader->pool_index) {
            tc_resource_map_remove(g_shader_hash_to_index, shader->source_hash);
        }
    }
}

static void shader_remove_hash_mapping(tc_shader* shader) {
    dependency_lock(&shaders);
    shader_remove_hash_mapping_locked(shader);
    dependency_unlock(&shaders);
}

static void shader_add_hash_mapping(tc_shader* shader) {
    if (!shader || shader->source_hash[0] == '\0') {
        return;
    }
    dependency_lock(&shaders);
    tc_resource_map_add(g_shader_hash_to_index, shader->source_hash, tc_pack_index(shader->pool_index));
    dependency_unlock(&shaders);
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

static bool shader_init_locked(void) {
    if (!g_shader_hash_to_index) {
        g_shader_hash_to_index = tc_resource_map_new(NULL);
        if (!g_shader_hash_to_index)
            return false;
    }
    return dependency_init_locked(&shaders);
}

void tc_shader_init(void) {
    dependency_lock(&shaders);
    bool ok = shader_init_locked();
    dependency_unlock(&shaders);
    if (!ok)
        tc_log_error("tc_shader_init: failed to initialize registry");
}

void tc_shader_shutdown(void) {
    for (uint32_t i = 0; i < shaders.pool.capacity; ++i) {
        tc_shader* shader = dependency_at_locked(&shaders, i);
        if (shader) {
            shader_free_data(shader);
            free(shader);
        }
    }
    tc_resource_map_free(g_shader_hash_to_index);
    g_shader_hash_to_index = NULL;
    dependency_shutdown(&shaders);
}

// ============================================================================
// Handle-based API
// ============================================================================

static tc_shader_handle shader_create(const char* uuid, bool exclusive, bool retain_new) {
    if (uuid && strlen(uuid) >= TC_UUID_SIZE) {
        tc_log_error("tc_shader_create: UUID too long");
        return TC_HANDLE_INVALID;
    }
    tc_shader* shader = calloc(1, sizeof(*shader));
    if (!shader) {
        tc_log_error("tc_shader_create: allocation failed");
        return TC_HANDLE_INVALID;
    }
    shader->ref_count = retain_new ? 1 : 0;
    shader->version = 1;
    shader->language = TC_SHADER_LANGUAGE_UNSPECIFIED;
    shader->artifact_policy = TC_SHADER_ARTIFACT_OPTIONAL;
    shader->program_role = TC_SHADER_PROGRAM_EXECUTABLE;
    shader->original_handle = tc_shader_handle_invalid();

    const char* error = NULL;
    dependency_lock(&shaders);
    if (!shader_init_locked()) {
        dependency_unlock(&shaders);
        free(shader);
        tc_log_error("tc_shader_create: initialization failed");
        return TC_HANDLE_INVALID;
    }
    if (uuid && *uuid) {
        tc_handle existing = dependency_lookup_locked(&shaders, shaders.uuids, uuid);
        if (!tc_handle_is_invalid(existing)) {
            dependency_unlock(&shaders);
            free(shader);
            if (exclusive)
                tc_log_warn("tc_shader_create: uuid '%s' already exists", uuid);
            return exclusive ? TC_HANDLE_INVALID : existing;
        }
        memcpy(shader->uuid, uuid, strlen(uuid) + 1);
    } else {
        do {
            tc_generate_prefixed_uuid(shader->uuid, sizeof(shader->uuid), "shader", &shaders.next_uuid);
        } while (tc_resource_map_contains(shaders.uuids, shader->uuid));
    }
    tc_handle h = dependency_insert_locked(&shaders, shader->uuid, shader, &error);
    shader->pool_index = h.index;
    shader->pool_generation = h.generation;
    dependency_unlock(&shaders);
    if (error) {
        free(shader);
        tc_log_error("tc_shader_create: %s", error);
    }
    return h;
}

tc_shader_handle tc_shader_create(const char* uuid) {
    return shader_create(uuid, true, false);
}

tc_shader_handle tc_shader_find(const char* uuid) {
    return dependency_find(&shaders, uuid);
}

tc_shader_handle tc_shader_find_by_hash(const char* hash) {
    dependency_lock(&shaders);
    tc_handle h = dependency_lookup_locked(&shaders, g_shader_hash_to_index, hash);
    dependency_unlock(&shaders);
    return h;
}

tc_shader_handle tc_shader_find_by_name(const char* name) {
    if (!name)
        return TC_HANDLE_INVALID;
    tc_handle h = TC_HANDLE_INVALID;
    dependency_lock(&shaders);
    for (uint32_t i = 0; i < shaders.pool.capacity; ++i) {
        tc_shader* shader = dependency_at_locked(&shaders, i);
        if (shader && shader->name && strcmp(shader->name, name) == 0) {
            h = (tc_handle){i, shaders.pool.generations[i]};
            break;
        }
    }
    dependency_unlock(&shaders);
    return h;
}

tc_shader_handle tc_shader_get_or_create(const char* uuid) {
    if (!uuid || !*uuid) {
        tc_log_warn("tc_shader_get_or_create: empty UUID");
        return TC_HANDLE_INVALID;
    }
    tc_handle existing = tc_shader_find(uuid);
    return tc_handle_is_invalid(existing) ? shader_create(uuid, false, false) : existing;
}

tc_shader* tc_shader_get(tc_shader_handle h) {
    return dependency_get(&shaders, h, "tc_shader");
}

bool tc_shader_is_valid(tc_shader_handle h) {
    return dependency_get(&shaders, h, NULL) != NULL;
}

bool tc_shader_acquire(tc_shader_handle h) {
    dependency_lock(&shaders);
    tc_shader* shader = dependency_get_locked(&shaders, h);
    const bool exhausted = shader && shader->ref_count == UINT32_MAX;
    const bool acquired = shader && !exhausted;
    if (acquired)
        ++shader->ref_count;
    dependency_unlock(&shaders);
    if (exhausted)
        tc_log_error("tc_shader_acquire: reference count exhausted");
    return acquired;
}

// Only the registry's own static pin may be removed by explicit destroy.
static void shader_retire_and_unlock(tc_shader_handle h, tc_shader* shader) {
    shader_remove_hash_mapping_locked(shader);
    dependency_retire_and_unlock(&shaders, h, shader->uuid);
    shader_free_data(shader);
    free(shader);
}

bool tc_shader_release_handle(tc_shader_handle h) {
    dependency_lock(&shaders);
    tc_shader* shader = dependency_get_locked(&shaders, h);
    if (!shader || shader->ref_count <= shader->is_static) {
        dependency_unlock(&shaders);
        if (shader)
            tc_log_error("tc_shader_release_handle: no owner for (%u,%u)", h.index, h.generation);
        return false;
    }
    if (--shader->ref_count == 0)
        shader_retire_and_unlock(h, shader);
    else
        dependency_unlock(&shaders);
    return true;
}

bool tc_shader_destroy(tc_shader_handle h) {
    dependency_lock(&shaders);
    tc_shader* shader = dependency_get_locked(&shaders, h);
    if (!shader || shader->ref_count > shader->is_static) {
        dependency_unlock(&shaders);
        if (shader)
            tc_log_error("tc_shader_destroy: (%u,%u) has live owners", h.index, h.generation);
        return false;
    }
    shader_retire_and_unlock(h, shader);
    return true;
}

bool tc_shader_registry_add_destroy_hook(tc_shader_destroy_hook_fn cb, void* user_data) {
    return dependency_add_hook(&shaders, cb, user_data);
}

void tc_shader_registry_remove_destroy_hook(tc_shader_destroy_hook_fn cb, void* user_data) {
    dependency_remove_hook(&shaders, cb, user_data);
}

bool tc_shader_contains(const char* uuid) {
    return !tc_handle_is_invalid(tc_shader_find(uuid));
}

size_t tc_shader_count(void) {
    return dependency_count(&shaders);
}

// ============================================================================
// Shader source operations
// ============================================================================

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

    // Remove from old hash mapping
    shader_remove_hash_mapping(shader);

    // Free old sources
    shader_free_data(shader);

    // Copy new sources
    shader->vertex_source = dup_string(desc->vertex_source);
    shader->fragment_source = dup_string(desc->fragment_source);
    shader->geometry_source = dup_string(desc->geometry_source);
    shader->vertex_entry = dup_string(ve);
    shader->fragment_entry = dup_string(fe);
    shader->geometry_entry = dup_string(ge);
    if (!shader->vertex_entry || !shader->fragment_entry || !shader->geometry_entry) {
        tc_log(TC_LOG_ERROR, "tc_shader_set_sources_desc: entry allocation failed");
        shader_free_data(shader);
        return false;
    }

    // Update hash
    memcpy(shader->source_hash, new_hash, TC_SHADER_HASH_LEN);

    // Add to hash map (find by hash for deduplication)
    shader_add_hash_mapping(shader);

    // Set name and path
    if (desc->name && desc->name[0] != '\0') {
        shader->name = tc_intern_string(desc->name);
    }
    if (desc->source_path && desc->source_path[0] != '\0') {
        shader->source_path = tc_intern_string(desc->source_path);
    }

    shader->version++;
    return true;
}

tc_shader_handle tc_shader_from_sources_desc(const tc_shader_create_desc* desc) {
    if (!desc) {
        tc_log(TC_LOG_ERROR, "tc_shader_from_sources_desc: desc required");
        return tc_shader_handle_invalid();
    }

    // NULL vertex_source is permitted for FS-only shaders — e.g. post-
    // effect passes that reuse RenderContext2's built-in FSQ vertex shader
    // and only need to register the FS in the tc_shader registry for
    // hash-based dedup + compile caching.
    if (!desc->sources.fragment_source) {
        tc_log(TC_LOG_ERROR, "tc_shader_from_sources_desc: fragment_source required");
        return tc_shader_handle_invalid();
    }

    if (!tc_shader_language_valid(desc->language)) {
        tc_log(TC_LOG_ERROR, "tc_shader_from_sources_desc: invalid shader language %u", (unsigned)desc->language);
        return tc_shader_handle_invalid();
    }
    if (!tc_shader_artifact_policy_valid(desc->artifact_policy)) {
        tc_log(
            TC_LOG_ERROR, "tc_shader_from_sources_desc: invalid artifact policy %u", (unsigned)desc->artifact_policy);
        return tc_shader_handle_invalid();
    }

    const bool named = desc->uuid && *desc->uuid;
    char hash[TC_SHADER_HASH_LEN];
    tc_shader_compute_extended_identity_hash(
        &desc->sources, desc->language, desc->artifact_policy, desc->surface_producer, hash);
    tc_shader_handle h = named ? tc_shader_find(desc->uuid) : tc_shader_find_by_hash(hash);
    if (!named && !tc_shader_handle_is_invalid(h))
        return h;

    // Hold the record across source setup, including callbacks. A new record
    // becomes discoverable by UUID as soon as it enters the registry, so its
    // first reference must already be in place at that point.
    const bool created = tc_shader_handle_is_invalid(h);
    if (created) {
        h = shader_create(desc->uuid, true, true);
        if (tc_shader_handle_is_invalid(h))
            return h;
    } else if (!tc_shader_acquire(h)) {
        return tc_shader_handle_invalid();
    }
    tc_shader* shader = tc_shader_get(h);
    if (created || shader->language != (uint32_t)desc->language ||
        shader->artifact_policy != (uint32_t)desc->artifact_policy || strcmp(shader->source_hash, hash) != 0) {
        if (created) {
            shader->language = (uint32_t)desc->language;
            shader->artifact_policy = (uint32_t)desc->artifact_policy;
        } else {
            tc_shader_set_language(shader, desc->language);
            tc_shader_set_artifact_policy(shader, desc->artifact_policy);
        }
        // For a pre-existing shader a false result may also mean identical
        // sources with a different surface producer.
        const bool changed = tc_shader_set_sources_desc(shader, &desc->sources);
        if ((created && !changed) || !tc_shader_set_surface_producer(shader, desc->surface_producer)) {
            tc_shader_release_handle(h);
            return tc_shader_handle_invalid();
        }
    }

    // The C factory hands out a weak result, including when it is an
    // unowned record waiting for its first wrapper.
    dependency_lock(&shaders);
    --shader->ref_count;
    dependency_unlock(&shaders);
    return h;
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
                                        NULL};
    tc_shader_handle h = tc_shader_from_sources_desc(&desc);
    if (tc_shader_handle_is_invalid(h))
        return h;

    tc_shader_retain_static(h);
    return h;
}

tc_shader_handle tc_shader_register_static_desc(const tc_shader_create_desc* desc) {
    if (!desc || !desc->uuid || desc->uuid[0] == '\0') {
        tc_log(TC_LOG_ERROR, "tc_shader_register_static_desc: descriptor with uuid required");
        return tc_shader_handle_invalid();
    }

    tc_shader_handle h = tc_shader_from_sources_desc(desc);
    if (tc_shader_handle_is_invalid(h))
        return h;

    tc_shader_retain_static(h);
    return h;
}

bool tc_shader_retain_static(tc_shader_handle handle) {
    dependency_lock(&shaders);
    tc_shader* shader = dependency_get_locked(&shaders, handle);
    const bool ok = shader && (shader->is_static || shader->ref_count != UINT32_MAX);
    if (ok && !shader->is_static) {
        shader->is_static = 1;
        ++shader->ref_count;
    }
    dependency_unlock(&shaders);
    if (!ok)
        tc_log_error("tc_shader_retain_static: cannot acquire (%u,%u)", handle.index, handle.generation);
    return ok;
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

    shader_remove_hash_mapping(shader);
    shader->language = (uint32_t)language;
    tc_shader_update_hash(shader);
    shader_add_hash_mapping(shader);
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

    shader_remove_hash_mapping(shader);
    shader->artifact_policy = (uint32_t)policy;
    tc_shader_update_hash(shader);
    shader_add_hash_mapping(shader);
    shader->version++;
    return true;
}

tc_shader_artifact_policy tc_shader_get_artifact_policy(const tc_shader* shader) {
    if (!shader || !tc_shader_artifact_policy_valid((tc_shader_artifact_policy)shader->artifact_policy)) {
        return TC_SHADER_ARTIFACT_OPTIONAL;
    }
    return (tc_shader_artifact_policy)shader->artifact_policy;
}

// ============================================================================
// Reference counting
// ============================================================================

void tc_shader_add_ref(tc_shader* shader) {
    if (!shader)
        return;
    dependency_lock(&shaders);
    bool exhausted = shader->ref_count == UINT32_MAX;
    if (!exhausted)
        ++shader->ref_count;
    dependency_unlock(&shaders);
    if (exhausted)
        tc_log_error("tc_shader_add_ref: reference count exhausted");
}

bool tc_shader_release(tc_shader* shader) {
    if (!shader)
        return false;
    dependency_lock(&shaders);
    if (shader->ref_count <= shader->is_static) {
        dependency_unlock(&shaders);
        tc_log_warn("tc_shader_release: no transient owner");
        return false;
    }
    const bool last = --shader->ref_count == 0;
    if (last && dependency_at_locked(&shaders, shader->pool_index) == shader) {
        const tc_handle h = {shader->pool_index, shaders.pool.generations[shader->pool_index]};
        shader_retire_and_unlock(h, shader);
    } else {
        dependency_unlock(&shaders);
    }
    return last;
}

// ============================================================================
// Variant support (registry stores relationship, caller manages variants)
// ============================================================================

void tc_shader_set_variant_info(tc_shader* shader, tc_shader_handle original, tc_shader_variant_op op) {
    if (!shader)
        return;

    dependency_lock(&shaders);
    const tc_shader* orig = dependency_get_locked(&shaders, original);
    if (!orig) {
        dependency_unlock(&shaders);
        tc_log(TC_LOG_WARN, "tc_shader_set_variant_info: invalid original handle");
        return;
    }
    const uint32_t version = orig->version;
    const tc_shader_language language = tc_shader_get_language(orig);
    const tc_shader_artifact_policy original_policy = tc_shader_get_artifact_policy(orig);
    dependency_unlock(&shaders);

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

bool tc_shader_variant_is_stale(tc_shader_handle variant) {
    // The weak original may retire on another executor. Inspect both
    // generations and the recorded revision in one protected operation.
    dependency_lock(&shaders);
    const tc_shader* v = dependency_get_locked(&shaders, variant);
    const tc_shader* orig = v && v->is_variant ? dependency_get_locked(&shaders, v->original_handle) : NULL;
    const bool stale = v && v->is_variant && (!orig || orig->version != v->original_version);
    dependency_unlock(&shaders);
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

// Legacy mutable traversal requires external ownership of the visited
// objects. Snapshot handles so callbacks may grow the pool or remove peers.
void tc_shader_foreach(tc_shader_iter_fn callback, void* user_data) {
    if (!callback)
        return;
    dependency_lock(&shaders);
    size_t n = shaders.pool.count;
    tc_handle* handles = n ? calloc(n, sizeof(*handles)) : NULL;
    size_t count = 0;
    if (handles) {
        for (uint32_t i = 0; i < shaders.pool.capacity; ++i)
            if (dependency_at_locked(&shaders, i))
                handles[count++] = (tc_handle){i, shaders.pool.generations[i]};
    }
    dependency_unlock(&shaders);
    if (n && !handles)
        tc_log_error("tc_shader_foreach: handle allocation failed");
    for (size_t i = 0; i < count; ++i) {
        tc_shader* data = dependency_get(&shaders, handles[i], NULL);
        if (data && !callback(handles[i], data, user_data))
            break;
    }
    free(handles);
}

// ============================================================================
// Info collection
// ============================================================================

typedef struct {
    tc_shader_info* infos;
    size_t count;
} shader_info_collector;

static bool collect_shader_info(tc_shader_handle h, tc_shader* shader, void* user_data) {
    shader_info_collector* collector = (shader_info_collector*)user_data;

    tc_shader_info* info = &collector->infos[collector->count++];
    info->handle = h;
    strncpy(info->uuid, shader->uuid, sizeof(info->uuid) - 1);
    info->uuid[sizeof(info->uuid) - 1] = '\0';
    strncpy(info->source_hash, shader->source_hash, sizeof(info->source_hash) - 1);
    info->source_hash[sizeof(info->source_hash) - 1] = '\0';
    info->name = shader->name;
    info->source_path = shader->source_path;
    info->ref_count = shader->ref_count;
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
    dependency_lock(&shaders);
    size_t n = shaders.pool.count;
    tc_shader_info* infos = n ? calloc(n, sizeof(*infos)) : NULL;
    shader_info_collector collector = {infos, 0};
    if (infos) {
        for (uint32_t i = 0; i < shaders.pool.capacity; ++i) {
            tc_shader* data = dependency_at_locked(&shaders, i);
            if (data)
                collect_shader_info((tc_handle){i, shaders.pool.generations[i]}, data, &collector);
        }
    }
    dependency_unlock(&shaders);
    if (n && !infos)
        tc_log_error("tc_shader_get_all_info: allocation failed");
    *count = collector.count;
    return infos;
}

// ============================================================================
// Material UBO layout transport
// ============================================================================

// ============================================================================
// Shader interface contract
// ============================================================================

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

    shader_remove_hash_mapping(shader);
    tc_shader_surface_producer_free_contents(&shader->surface_producer);
    shader->surface_producer = next;
    shader->has_surface_producer = 1;
    shader->program_role = TC_SHADER_PROGRAM_SURFACE_PRODUCER;
    tc_shader_update_hash(shader);
    shader_add_hash_mapping(shader);
    shader->version++;
    return true;
}

void tc_shader_clear_surface_producer(tc_shader* shader) {
    if (!shader || !shader->has_surface_producer)
        return;

    shader_remove_hash_mapping(shader);
    tc_shader_surface_producer_free_contents(&shader->surface_producer);
    shader->has_surface_producer = 0;
    shader->program_role = TC_SHADER_PROGRAM_EXECUTABLE;
    tc_shader_update_hash(shader);
    shader_add_hash_mapping(shader);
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

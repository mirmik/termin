// tc_archetype.c - SoA archetype storage implementation
#include "tc_entity_pool_internal.h"
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>

#ifdef _WIN32
#define tc_strdup _strdup
#else
#define tc_strdup strdup
#endif

#define ARCHETYPE_INITIAL_CAPACITY 16

// ============================================================================
// SoA Type Registry
// ============================================================================

static tc_soa_type_registry g_soa_registry;

tc_soa_type_registry* tc_soa_global_registry(void) {
    return &g_soa_registry;
}

tc_soa_type_id tc_soa_register_type(tc_soa_type_registry* reg, const tc_soa_type_desc* desc) {
    if (!reg || !desc)
        return TC_SOA_TYPE_INVALID;
    if (desc->element_size == 0) {
        tc_log_error("[tc_soa] Cannot register type '%s': element_size is 0", desc->name ? desc->name : "?");
        return TC_SOA_TYPE_INVALID;
    }

    // Dedup: if a type with the same name already exists, return its id
    if (desc->name) {
        for (size_t i = 0; i < reg->count; i++) {
            if (reg->types[i].name && strcmp(reg->types[i].name, desc->name) == 0) {
                return (tc_soa_type_id)i;
            }
        }
    }

    if (reg->count >= TC_SOA_MAX_TYPES) {
        tc_log_error("[tc_soa] Cannot register type '%s': max %d types reached",
                     desc->name ? desc->name : "?",
                     TC_SOA_MAX_TYPES);
        return TC_SOA_TYPE_INVALID;
    }

    tc_soa_type_id id = (tc_soa_type_id)reg->count;
    tc_soa_type_desc* slot = &reg->types[id];
    slot->name = desc->name ? tc_strdup(desc->name) : NULL;
    slot->element_size = desc->element_size;
    slot->alignment = desc->alignment > 0 ? desc->alignment : 8;
    slot->init = desc->init;
    slot->destroy = desc->destroy;
    reg->count++;
    return id;
}

const tc_soa_type_desc* tc_soa_get_type(const tc_soa_type_registry* reg, tc_soa_type_id id) {
    if (!reg || id >= TC_SOA_MAX_TYPES || id >= reg->count)
        return NULL;
    return &reg->types[id];
}

// ============================================================================
// Archetype internals
// ============================================================================

// Find index of type_id in archetype's type_ids array. Returns -1 if not found.
static int archetype_find_type_index(const tc_archetype* arch, tc_soa_type_id type_id) {
    for (size_t i = 0; i < arch->type_count; i++) {
        if (arch->type_ids[i] == type_id)
            return (int)i;
        if (arch->type_ids[i] > type_id)
            return -1; // sorted, no point continuing
    }
    return -1;
}

bool tc_archetype_reserve_rows(tc_archetype* arch, size_t required, const tc_soa_type_registry* reg,
                               tc_calloc_fn allocate) {
    if (required <= arch->capacity)
        return true;
    size_t capacity = arch->capacity ? arch->capacity : ARCHETYPE_INITIAL_CAPACITY;
    while (capacity < required) {
        if (capacity > SIZE_MAX / 2)
            return false;
        capacity *= 2;
    }
    tc_entity_id* entities = allocate(capacity, sizeof(*entities));
    if (!entities)
        return false;
    void* columns[TC_SOA_MAX_TYPES];
    for (size_t i = 0; i < arch->type_count; ++i) {
        size_t size = tc_soa_get_type(reg, arch->type_ids[i])->element_size;
        columns[i] = allocate(capacity, size);
        if (!columns[i]) {
            while (i)
                free(columns[--i]);
            free(entities);
            return false;
        }
        memcpy(columns[i], arch->data[i], arch->count * size);
    }
    memcpy(entities, arch->entities, arch->count * sizeof(*entities));
    free(arch->entities);
    arch->entities = entities;
    for (size_t i = 0; i < arch->type_count; ++i) {
        free(arch->data[i]);
        arch->data[i] = columns[i];
    }
    arch->capacity = capacity;
    return true;
}

// ============================================================================
// Archetype public API
// ============================================================================

tc_archetype* tc_archetype_create(uint64_t type_mask,
                                  const tc_soa_type_id* type_ids,
                                  size_t type_count,
                                  const tc_soa_type_registry* reg) {
    if (type_count > TC_SOA_MAX_TYPES || (type_count && !type_ids)) {
        tc_log_error("[tc_archetype] Invalid type list during create");
        return NULL;
    }
    tc_archetype* arch = (tc_archetype*)calloc(1, sizeof(tc_archetype));
    if (!arch) {
        tc_log_error("[tc_archetype] Cannot allocate archetype");
        return NULL;
    }

    arch->type_mask = type_mask;
    arch->capacity = ARCHETYPE_INITIAL_CAPACITY;
    arch->entities = (tc_entity_id*)calloc(arch->capacity, sizeof(tc_entity_id));
    arch->type_ids = (tc_soa_type_id*)malloc(type_count * sizeof(tc_soa_type_id));
    arch->data = (void**)calloc(type_count, sizeof(void*));
    if (!arch->entities || (type_count && (!arch->type_ids || !arch->data))) {
        tc_log_error("[tc_archetype] Cannot allocate archetype storage");
        tc_archetype_destroy(arch, reg);
        return NULL;
    }

    // Copy and sort type_ids
    if (type_count)
        memcpy(arch->type_ids, type_ids, type_count * sizeof(tc_soa_type_id));
    // Simple insertion sort (type_count <= 64)
    for (size_t i = 1; i < type_count; i++) {
        tc_soa_type_id key = arch->type_ids[i];
        size_t j = i;
        while (j > 0 && arch->type_ids[j - 1] > key) {
            arch->type_ids[j] = arch->type_ids[j - 1];
            j--;
        }
        arch->type_ids[j] = key;
    }

    // Only completed columns are visible to cleanup on a later failure.
    for (size_t i = 0; i < type_count; i++) {
        const tc_soa_type_desc* desc = tc_soa_get_type(reg, arch->type_ids[i]);
        if (!desc) {
            tc_log_error("[tc_archetype] Invalid type_id %d during create", arch->type_ids[i]);
            tc_archetype_destroy(arch, reg);
            return NULL;
        }
        arch->data[i] = calloc(arch->capacity, desc->element_size);
        if (!arch->data[i]) {
            tc_log_error("[tc_archetype] Cannot allocate column for type_id %d", arch->type_ids[i]);
            tc_archetype_destroy(arch, reg);
            return NULL;
        }
        ++arch->type_count;
    }

    return arch;
}

void tc_archetype_destroy(tc_archetype* arch, const tc_soa_type_registry* reg) {
    if (!arch)
        return;

    // Call destroy on all live elements
    for (size_t ti = 0; ti < arch->type_count; ti++) {
        const tc_soa_type_desc* desc = tc_soa_get_type(reg, arch->type_ids[ti]);
        if (desc && desc->destroy && arch->data[ti]) {
            for (size_t row = 0; row < arch->count; row++) {
                desc->destroy((char*)arch->data[ti] + row * desc->element_size);
            }
        }
        free(arch->data[ti]);
    }

    free(arch->data);
    free(arch->entities);
    free(arch->type_ids);
    free(arch);
}

static uint32_t reserve_row(tc_archetype* arch, tc_entity_id entity, const tc_soa_type_registry* reg) {
    if (!tc_archetype_reserve_rows(arch, arch->count + 1, reg, calloc)) {
        tc_log_error("[tc_archetype] cannot grow row storage");
        return UINT32_MAX;
    }

    uint32_t row = (uint32_t)arch->count;
    arch->entities[row] = entity;

    return row;
}

static void init_element(const tc_soa_type_desc* desc, void* ptr) {
    // A reused slot may still contain the bytes of a destroyed or relocated value.
    memset(ptr, 0, desc->element_size);
    if (desc->init)
        desc->init(ptr);
}

uint32_t tc_archetype_alloc_row(tc_archetype* arch, tc_entity_id entity, const tc_soa_type_registry* reg) {
    uint32_t row = reserve_row(arch, entity, reg);
    if (row == UINT32_MAX)
        return row;
    for (size_t i = 0; i < arch->type_count; i++) {
        const tc_soa_type_desc* desc = tc_soa_get_type(reg, arch->type_ids[i]);
        void* ptr = (char*)arch->data[i] + row * desc->element_size;
        init_element(desc, ptr);
    }

    arch->count++;
    return row;
}

// Internal swap-remove without calling destroy (shared by free_row and detach_row)
static tc_entity_id archetype_swap_remove(tc_archetype* arch, uint32_t row, const tc_soa_type_registry* reg) {
    uint32_t last = (uint32_t)(arch->count - 1);
    tc_entity_id swapped = TC_ENTITY_ID_INVALID;

    if (row != last) {
        swapped = arch->entities[last];
        arch->entities[row] = swapped;

        for (size_t i = 0; i < arch->type_count; i++) {
            const tc_soa_type_desc* desc = tc_soa_get_type(reg, arch->type_ids[i]);
            size_t sz = desc->element_size;
            void* dst = (char*)arch->data[i] + row * sz;
            void* src = (char*)arch->data[i] + last * sz;
            memcpy(dst, src, sz);
        }
    }

    arch->count--;
    return swapped;
}

tc_entity_id tc_archetype_move_row(tc_archetype* src,
                                   uint32_t src_row,
                                   tc_archetype* dst,
                                   tc_entity_id dst_id,
                                   uint32_t* dst_row,
                                   const tc_soa_type_registry* reg) {
    *dst_row = reserve_row(dst, dst_id, reg);
    if (*dst_row == UINT32_MAX)
        return TC_ENTITY_ID_INVALID;

    // Merge the sorted columns. Common values transfer ownership by relocation.
    size_t i = 0, j = 0;
    while (i < src->type_count || j < dst->type_count) {
        tc_soa_type_id old_type = i < src->type_count ? src->type_ids[i] : TC_SOA_TYPE_INVALID;
        tc_soa_type_id new_type = j < dst->type_count ? dst->type_ids[j] : TC_SOA_TYPE_INVALID;
        const tc_soa_type_desc* desc = tc_soa_get_type(reg, old_type < new_type ? old_type : new_type);
        size_t size = desc->element_size;
        if (old_type == new_type) {
            memcpy((char*)dst->data[j] + *dst_row * size, (char*)src->data[i] + src_row * size, size);
            ++i;
            ++j;
        } else if (old_type < new_type) {
            if (desc->destroy)
                desc->destroy((char*)src->data[i] + src_row * size);
            ++i;
        } else {
            init_element(desc, (char*)dst->data[j] + *dst_row * size);
            ++j;
        }
    }
    dst->count++;
    return archetype_swap_remove(src, src_row, reg);
}

tc_entity_id tc_archetype_free_row(tc_archetype* arch, uint32_t row, const tc_soa_type_registry* reg) {
    if (!arch || row >= arch->count)
        return TC_ENTITY_ID_INVALID;

    // Call destroy on elements being removed
    for (size_t i = 0; i < arch->type_count; i++) {
        const tc_soa_type_desc* desc = tc_soa_get_type(reg, arch->type_ids[i]);
        if (desc && desc->destroy) {
            void* ptr = (char*)arch->data[i] + row * desc->element_size;
            desc->destroy(ptr);
        }
    }

    return archetype_swap_remove(arch, row, reg);
}

tc_entity_id tc_archetype_detach_row(tc_archetype* arch, uint32_t row, const tc_soa_type_registry* reg) {
    if (!arch || row >= arch->count)
        return TC_ENTITY_ID_INVALID;
    // Swap-remove WITHOUT calling destroy — data was already copied elsewhere
    return archetype_swap_remove(arch, row, reg);
}

void* tc_archetype_get_array(const tc_archetype* arch, tc_soa_type_id type_id) {
    if (!arch)
        return NULL;
    int idx = archetype_find_type_index(arch, type_id);
    if (idx < 0)
        return NULL;
    return arch->data[idx];
}

void* tc_archetype_get_element(const tc_archetype* arch,
                               uint32_t row,
                               tc_soa_type_id type_id,
                               const tc_soa_type_registry* reg) {
    if (!arch || row >= arch->count)
        return NULL;
    int idx = archetype_find_type_index(arch, type_id);
    if (idx < 0)
        return NULL;
    const tc_soa_type_desc* desc = tc_soa_get_type(reg, arch->type_ids[idx]);
    if (!desc)
        return NULL;
    return (char*)arch->data[idx] + row * desc->element_size;
}

// ============================================================================
// SoA Query
// ============================================================================

tc_soa_query tc_soa_query_init(tc_archetype** archetypes,
                               size_t archetype_count,
                               const tc_soa_type_id* required,
                               size_t required_count,
                               const tc_soa_type_id* excluded,
                               size_t excluded_count) {
    tc_soa_query q;
    memset(&q, 0, sizeof(q));

    q._archetypes = archetypes;
    q._archetype_count = archetype_count;
    q._archetype_idx = 0;
    q.required_types = required;
    q.required_count = required_count;

    // Build masks
    q.required_mask = 0;
    for (size_t i = 0; i < required_count; i++) {
        q.required_mask |= (1ULL << required[i]);
    }

    q.excluded_mask = 0;
    for (size_t i = 0; i < excluded_count; i++) {
        q.excluded_mask |= (1ULL << excluded[i]);
    }

    return q;
}

bool tc_soa_query_next(tc_soa_query* q, tc_soa_chunk* out) {
    if (!q || !out)
        return false;

    while (q->_archetype_idx < q->_archetype_count) {
        tc_archetype* arch = q->_archetypes[q->_archetype_idx];
        q->_archetype_idx++;

        if (!arch || arch->count == 0)
            continue;

        // Check masks
        if ((arch->type_mask & q->required_mask) != q->required_mask)
            continue;
        if (arch->type_mask & q->excluded_mask)
            continue;

        // Fill chunk
        out->entities = arch->entities;
        out->count = arch->count;

        // Map required types to data arrays
        for (size_t i = 0; i < q->required_count; i++) {
            out->data[i] = tc_archetype_get_array(arch, q->required_types[i]);
        }

        return true;
    }

    return false;
}

#include "tc_entity_pool_internal.h"

#include <tcbase/tc_log.h>

#include <stdlib.h>

tc_soa_type_id tc_entity_pool_register_soa_type(tc_entity_pool* pool, const tc_soa_type_desc* desc) {
    (void)pool;
    if (!desc)
        return TC_SOA_TYPE_INVALID;
    return tc_soa_register_type(tc_soa_global_registry(), desc);
}

tc_archetype* tc_entity_pool_ensure_archetype(tc_entity_pool* pool, uint64_t mask) {
    uint64_t arch_idx;
    if (tc_u64_map_get(pool->archetype_by_mask, mask, &arch_idx)) {
        return pool->archetypes[(size_t)arch_idx];
    }

    tc_soa_type_id type_ids[TC_SOA_MAX_TYPES];
    size_t type_count = 0;
    for (int bit = 0; bit < TC_SOA_MAX_TYPES; ++bit) {
        if (mask & (1ULL << bit)) {
            type_ids[type_count++] = (tc_soa_type_id)bit;
        }
    }

    tc_archetype* archetype = tc_archetype_create(mask, type_ids, type_count, tc_soa_global_registry());
    if (!archetype)
        return NULL;

    if (pool->archetype_count >= pool->archetype_capacity) {
        size_t new_capacity = pool->archetype_capacity == 0 ? 8 : pool->archetype_capacity * 2;
        tc_archetype** archetypes = realloc(pool->archetypes, new_capacity * sizeof(tc_archetype*));
        if (!archetypes) {
            tc_log_error("[tc_entity_pool] failed to grow archetype storage to %zu entries", new_capacity);
            tc_archetype_destroy(archetype, tc_soa_global_registry());
            return NULL;
        }
        pool->archetypes = archetypes;
        pool->archetype_capacity = new_capacity;
    }

    size_t index = pool->archetype_count;
    tc_u64_map_set(pool->archetype_by_mask, mask, (uint64_t)index);
    if (!tc_u64_map_get(pool->archetype_by_mask, mask, &arch_idx) || arch_idx != index) {
        tc_log_error("[tc_entity_pool] failed to index archetype");
        tc_archetype_destroy(archetype, tc_soa_global_registry());
        return NULL;
    }
    pool->archetypes[pool->archetype_count++] = archetype;
    return archetype;
}

void tc_entity_pool_move_soa(
    tc_entity_pool* src, tc_entity_id src_id, tc_entity_pool* dst, tc_entity_id dst_id, tc_archetype* target) {
    uint32_t old_index = src->soa_archetype_ids[src_id.index];
    uint32_t old_row = src->soa_archetype_rows[src_id.index];
    uint32_t new_row = 0;
    const tc_soa_type_registry* reg = tc_soa_global_registry();

    if (old_index != UINT32_MAX) {
        tc_archetype* old = src->archetypes[old_index];
        tc_entity_id swapped = target ? tc_archetype_move_row(old, old_row, target, dst_id, &new_row, reg)
                                      : tc_archetype_free_row(old, old_row, reg);
        if (new_row == UINT32_MAX)
            return;
        if (tc_entity_id_valid(swapped))
            src->soa_archetype_rows[swapped.index] = old_row;
        src->soa_archetype_ids[src_id.index] = UINT32_MAX;
        src->soa_archetype_rows[src_id.index] = 0;
        src->soa_type_masks[src_id.index] = 0;
    } else if (target) {
        new_row = tc_archetype_alloc_row(target, dst_id, reg);
        if (new_row == UINT32_MAX)
            return;
    }

    if (target) {
        uint64_t index;
        tc_u64_map_get(dst->archetype_by_mask, target->type_mask, &index);
        dst->soa_archetype_ids[dst_id.index] = (uint32_t)index;
        dst->soa_archetype_rows[dst_id.index] = new_row;
        dst->soa_type_masks[dst_id.index] = target->type_mask;
    }
}

static void set_soa_mask(tc_entity_pool* pool, tc_entity_id id, uint64_t mask) {
    if (mask == pool->soa_type_masks[id.index])
        return;
    tc_archetype* target = mask ? tc_entity_pool_ensure_archetype(pool, mask) : NULL;
    if (mask && !target) {
        tc_log_error("[tc_entity_pool] failed to create archetype for mask 0x%llx", (unsigned long long)mask);
        return;
    }
    tc_entity_pool_move_soa(pool, id, pool, id, target);
}

void tc_entity_pool_add_soa(tc_entity_pool* pool, tc_entity_id id, tc_soa_type_id type) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    if (type >= tc_soa_global_registry()->count) {
        tc_log_error("[tc_entity_pool] add_soa: invalid type_id %d", type);
        return;
    }
    set_soa_mask(pool, id, pool->soa_type_masks[id.index] | (1ULL << type));
}

void tc_entity_pool_remove_soa(tc_entity_pool* pool, tc_entity_id id, tc_soa_type_id type) {
    if (!tc_entity_pool_alive(pool, id) || type >= tc_soa_global_registry()->count)
        return;
    set_soa_mask(pool, id, pool->soa_type_masks[id.index] & ~(1ULL << type));
}

bool tc_entity_pool_has_soa(const tc_entity_pool* pool, tc_entity_id id, tc_soa_type_id type) {
    if (!pool || !tc_entity_pool_alive(pool, id))
        return false;
    if (type >= TC_SOA_MAX_TYPES)
        return false;
    return (pool->soa_type_masks[id.index] & (1ULL << type)) != 0;
}

void* tc_entity_pool_get_soa(const tc_entity_pool* pool, tc_entity_id id, tc_soa_type_id type) {
    if (!pool || !tc_entity_pool_alive(pool, id))
        return NULL;
    if (type >= tc_soa_global_registry()->count)
        return NULL;

    uint32_t index = id.index;
    if (pool->soa_archetype_ids[index] == UINT32_MAX)
        return NULL;
    if (!(pool->soa_type_masks[index] & (1ULL << type)))
        return NULL;

    tc_archetype* archetype = pool->archetypes[pool->soa_archetype_ids[index]];
    uint32_t row = pool->soa_archetype_rows[index];
    return tc_archetype_get_element(archetype, row, type, tc_soa_global_registry());
}

uint64_t tc_entity_pool_soa_mask(const tc_entity_pool* pool, tc_entity_id id) {
    if (!pool || !tc_entity_pool_alive(pool, id))
        return 0;
    return pool->soa_type_masks[id.index];
}

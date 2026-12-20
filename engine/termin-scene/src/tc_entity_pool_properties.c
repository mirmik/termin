#include "tc_entity_pool_internal.h"

#include <tcbase/tc_log.h>

uint64_t tc_entity_pool_runtime_id(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return 0;
    return pool->runtime_ids[id.index];
}

bool tc_entity_pool_visible(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return false;
    return pool->visible[id.index] && !pool->presentation_hidden[id.index];
}

void tc_entity_pool_set_visible(tc_entity_pool* pool, tc_entity_id id, bool v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->visible[id.index] = v;
}

bool tc_entity_pool_enabled(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return false;
    return pool->enabled[id.index];
}

void tc_entity_pool_set_enabled(tc_entity_pool* pool, tc_entity_id id, bool v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->enabled[id.index] = v;
}

bool tc_entity_pool_pickable(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return false;
    return pool->pickable[id.index] && !pool->presentation_hidden[id.index];
}

void tc_entity_pool_set_pickable(tc_entity_pool* pool, tc_entity_id id, bool v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->pickable[id.index] = v;
}

bool tc_entity_pool_selectable(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return false;
    return pool->selectable[id.index];
}

void tc_entity_pool_set_selectable(tc_entity_pool* pool, tc_entity_id id, bool v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->selectable[id.index] = v;
}

int tc_entity_pool_priority(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return 0;
    return pool->priorities[id.index];
}

void tc_entity_pool_set_priority(tc_entity_pool* pool, tc_entity_id id, int v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->priorities[id.index] = v;
}

uint64_t tc_entity_pool_layer(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return 0;
    return pool->layers[id.index];
}

void tc_entity_pool_set_layer(tc_entity_pool* pool, tc_entity_id id, uint64_t v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    if (v >= 64) {
        tc_log(TC_LOG_ERROR,
               "[tc_entity_pool_set_layer] rejected layer %llu for entity idx=%u: valid range is 0..63",
               (unsigned long long)v,
               id.index);
        return;
    }
    pool->layers[id.index] = v;
}

uint64_t tc_entity_pool_flags(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return 0;
    return pool->entity_flags[id.index];
}

void tc_entity_pool_set_flags(tc_entity_pool* pool, tc_entity_id id, uint64_t v) {
    if (!tc_entity_pool_alive(pool, id))
        return;
    pool->entity_flags[id.index] = v;
}

uint32_t tc_entity_pool_pick_id(const tc_entity_pool* pool, tc_entity_id id) {
    if (!tc_entity_pool_alive(pool, id))
        return 0;
    return pool->pick_ids[id.index];
}

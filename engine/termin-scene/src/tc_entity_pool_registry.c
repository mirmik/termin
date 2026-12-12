// tc_entity_pool_registry.c - Registry for entity pools with generational handles
#include "core/tc_entity_pool_registry.h"
#include "core/tc_entity_pool.h"
#include <stdlib.h>
#include <tcbase/tc_log.h>

#define MAX_ENTITY_POOLS 64

typedef struct {
    tc_entity_pool* pool;
    uint32_t generation;
} PoolSlot;

typedef struct {
    PoolSlot slots[MAX_ENTITY_POOLS];
    uint32_t free_stack[MAX_ENTITY_POOLS];
    size_t free_count;
} EntityPoolRegistry;

static EntityPoolRegistry* g_registry = NULL;
static tc_entity_pool_handle g_standalone_handle = {UINT32_MAX, 0};

bool tc_entity_pool_registry_init(void) {
    if (g_registry)
        return true;

    EntityPoolRegistry* registry = calloc(1, sizeof(*registry));
    if (!registry) {
        tc_log_error("[tc_entity_pool_registry] allocation failed");
        return false;
    }

    for (uint32_t i = 0; i < MAX_ENTITY_POOLS; ++i)
        registry->free_stack[i] = MAX_ENTITY_POOLS - 1 - i;
    registry->free_count = MAX_ENTITY_POOLS;
    g_registry = registry;
    return true;
}

void tc_entity_pool_registry_shutdown(void) {
    if (!g_registry)
        return;

    for (uint32_t i = 0; i < MAX_ENTITY_POOLS; ++i) {
        PoolSlot* slot = &g_registry->slots[i];
        if (slot->pool)
            tc_entity_pool_registry_destroy((tc_entity_pool_handle){i, slot->generation});
    }

    free(g_registry);
    g_registry = NULL;
    g_standalone_handle = TC_ENTITY_POOL_HANDLE_INVALID;
}

tc_entity_pool* tc_entity_pool_registry_get(tc_entity_pool_handle h) {
    if (!g_registry || h.index >= MAX_ENTITY_POOLS)
        return NULL;
    const PoolSlot* slot = &g_registry->slots[h.index];
    return slot->generation == h.generation ? slot->pool : NULL;
}

bool tc_entity_pool_registry_alive(tc_entity_pool_handle h) {
    return tc_entity_pool_registry_get(h) != NULL;
}

static bool registry_has_space(void) {
    if (!tc_entity_pool_registry_init())
        return false;
    if (g_registry->free_count == 0) {
        tc_log_error("[tc_entity_pool_registry] max capacity of %d pools reached", MAX_ENTITY_POOLS);
        return false;
    }
    return true;
}

// Only commit the slot after all fallible work has succeeded.
static tc_entity_pool_handle insert_pool(tc_entity_pool* pool) {
    uint32_t index = g_registry->free_stack[--g_registry->free_count];
    PoolSlot* slot = &g_registry->slots[index];
    slot->pool = pool;
    return (tc_entity_pool_handle){index, slot->generation};
}

tc_entity_pool_handle tc_entity_pool_registry_create(size_t initial_capacity) {
    if (!registry_has_space())
        return TC_ENTITY_POOL_HANDLE_INVALID;

    tc_entity_pool* pool = tc_entity_pool_create(initial_capacity);
    if (!pool)
        return TC_ENTITY_POOL_HANDLE_INVALID;
    return insert_pool(pool);
}

void tc_entity_pool_registry_destroy(tc_entity_pool_handle h) {
    tc_entity_pool* pool = tc_entity_pool_registry_get(h);
    if (!pool)
        return;

    // Entity removal callbacks still need to resolve the owning pool.
    tc_entity_pool_destroy(pool);
    PoolSlot* slot = &g_registry->slots[h.index];
    slot->pool = NULL;
    ++slot->generation;
    g_registry->free_stack[g_registry->free_count++] = h.index;
}

tc_entity_pool_handle tc_entity_pool_registry_find(tc_entity_pool* pool) {
    if (!g_registry || !pool)
        return TC_ENTITY_POOL_HANDLE_INVALID;

    for (uint32_t i = 0; i < MAX_ENTITY_POOLS; ++i) {
        const PoolSlot* slot = &g_registry->slots[i];
        if (slot->pool == pool)
            return (tc_entity_pool_handle){i, slot->generation};
    }
    return TC_ENTITY_POOL_HANDLE_INVALID;
}

tc_entity_pool_handle tc_entity_pool_registry_register(tc_entity_pool* pool) {
    if (!pool)
        return TC_ENTITY_POOL_HANDLE_INVALID;

    tc_entity_pool_handle existing = tc_entity_pool_registry_find(pool);
    if (tc_entity_pool_handle_valid(existing))
        return existing;
    if (!registry_has_space())
        return TC_ENTITY_POOL_HANDLE_INVALID;
    return insert_pool(pool);
}

tc_entity_pool_handle tc_entity_pool_standalone_handle(void) {
    if (!tc_entity_pool_registry_alive(g_standalone_handle))
        g_standalone_handle = tc_entity_pool_registry_create(1024);
    return g_standalone_handle;
}

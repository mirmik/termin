// tc_entity_pool_registry.c - Registry for entity pools with generational handles
#include "core/tc_entity_pool_registry.h"
#include "core/tc_entity_pool.h"
#include "core/tc_scene.h"
#include "tc_entity_pool_internal.h"
#include "tc_slot_generation.h"
#include <stdlib.h>
#include <tcbase/tc_log.h>

#define MAX_ENTITY_POOLS 64

typedef struct {
    tc_entity_pool* pool;
    uint32_t generation;
    bool destroying;
} PoolSlot;

typedef struct {
    PoolSlot slots[MAX_ENTITY_POOLS];
    uint32_t free_stack[MAX_ENTITY_POOLS];
    size_t free_count;
    size_t destroy_depth;
    bool shutting_down;
} EntityPoolRegistry;

static EntityPoolRegistry* g_registry = NULL;
static uint64_t g_next_pool_generation[MAX_ENTITY_POOLS];
static tc_entity_pool_handle g_standalone_handle = {UINT32_MAX, 0};

bool tc_entity_pool_registry_init(void) {
    if (g_registry)
        return true;

    EntityPoolRegistry* registry = calloc(1, sizeof(*registry));
    if (!registry) {
        tc_log_error("[tc_entity_pool_registry] allocation failed");
        return false;
    }

    for (uint32_t i = MAX_ENTITY_POOLS; i > 0; --i) {
        uint32_t index = i - 1;
        if (tc_slot_generation_available(g_next_pool_generation[index]))
            registry->free_stack[registry->free_count++] = index;
    }
    g_registry = registry;
    return true;
}

bool tc_entity_pool_registry_shutting_down(void) {
    return g_registry && g_registry->shutting_down;
}

bool tc_entity_pool_registry_destroying_pool(void) {
    return g_registry && g_registry->destroy_depth != 0;
}

void tc_entity_pool_registry_shutdown(void) {
    if (!g_registry)
        return;
    if (g_registry->shutting_down || g_registry->destroy_depth != 0) {
        tc_log_error("[tc_entity_pool_registry] refused recursive shutdown during pool destruction");
        return;
    }
    if (tc_scene_pool_count() != 0) {
        tc_log_error("[tc_entity_pool_registry] cannot shut down while scenes own entity pools");
        return;
    }

    g_registry->shutting_down = true;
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
    if (g_registry->shutting_down) {
        tc_log_error("[tc_entity_pool_registry] cannot register pools during shutdown");
        return false;
    }
    if (g_registry->free_count == 0) {
        tc_log_error("[tc_entity_pool_registry] no free slots (capacity %d)", MAX_ENTITY_POOLS);
        return false;
    }
    return true;
}

// Only commit the slot after all fallible work has succeeded.
static tc_entity_pool_handle insert_pool(tc_entity_pool* pool) {
    uint32_t index = g_registry->free_stack[--g_registry->free_count];
    PoolSlot* slot = &g_registry->slots[index];
    slot->generation = (uint32_t)g_next_pool_generation[index];
    slot->pool = pool;
    pool->registry_handle = (tc_entity_pool_handle){index, slot->generation};
    return pool->registry_handle;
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
    if (tc_entity_pool_handle_eq(tc_scene_entity_pool_handle(pool->scene), h)) {
        tc_log_error("[tc_entity_pool_registry] only the owning scene can destroy its pool");
        return;
    }
    tc_entity_pool_registry_destroy_owned(h);
}

void tc_entity_pool_registry_destroy_owned(tc_entity_pool_handle h) {
    tc_entity_pool* pool = tc_entity_pool_registry_get(h);
    if (!pool)
        return;
    PoolSlot* slot = &g_registry->slots[h.index];
    if (slot->destroying)
        return;

    // Entity removal callbacks still need to resolve the owning pool.
    slot->destroying = true;
    g_registry->destroy_depth++;
    tc_entity_pool_destroy_owned(pool);
    g_registry->destroy_depth--;
    slot->destroying = false;
    slot->pool = NULL;
    if (tc_slot_advance_generation(&g_next_pool_generation[h.index]))
        g_registry->free_stack[g_registry->free_count++] = h.index;
    else
        tc_log_error("[tc_entity_pool_registry] retired slot %u after generation exhaustion", h.index);
}

tc_entity_pool_handle tc_entity_pool_registry_find(tc_entity_pool* pool) {
    if (!pool)
        return TC_ENTITY_POOL_HANDLE_INVALID;
    // A live pool is registered at most once. Do not scan unrelated slots
    // that may be allocated or released while a private scene is in use.
    tc_entity_pool_handle h = pool->registry_handle;
    return tc_entity_pool_registry_get(h) == pool ? h : TC_ENTITY_POOL_HANDLE_INVALID;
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

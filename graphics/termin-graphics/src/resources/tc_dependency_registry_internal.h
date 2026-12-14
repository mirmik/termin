#pragma once

// Shared lifetime machinery for the two mutable registries referenced by
// material snapshots. Only the slot array moves. Borrowed data still requires
// a live owner and external exclusion against mutations of the same payload.
#include <tcbase/tc_log.h>
#include <tcbase/tc_pool.h>
#include <tcbase/tc_registry_utils.h>
#include <tcbase/tc_resource_map.h>
#include <tcbase/tc_uuid.h>

#ifdef _WIN32
#include <windows.h>
typedef SRWLOCK dependency_mutex;
typedef CONDITION_VARIABLE dependency_condition;
#define DEPENDENCY_REGISTRY_INIT {SRWLOCK_INIT, CONDITION_VARIABLE_INIT}
#else
#include <pthread.h>
typedef pthread_mutex_t dependency_mutex;
typedef pthread_cond_t dependency_condition;
#define DEPENDENCY_REGISTRY_INIT {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER}
#endif

typedef void (*dependency_destroy_fn)(uint32_t index, void* user);
typedef struct dependency_hook {
    dependency_destroy_fn callback;
    void* user;
    unsigned active;
    bool removing;
} dependency_hook;

typedef struct dependency_registry {
    dependency_mutex mutex;
    dependency_condition idle;
    tc_pool pool;
    tc_pool_generation_epoch epoch;
    tc_resource_map* uuids;
    uint64_t next_uuid;
    size_t retiring;
    dependency_hook hooks[16];
} dependency_registry;

static inline void dependency_lock(dependency_registry* r) {
#ifdef _WIN32
    AcquireSRWLockExclusive(&r->mutex);
#else
    pthread_mutex_lock(&r->mutex);
#endif
}

static inline void dependency_unlock(dependency_registry* r) {
#ifdef _WIN32
    ReleaseSRWLockExclusive(&r->mutex);
#else
    pthread_mutex_unlock(&r->mutex);
#endif
}

static inline bool dependency_init_locked(dependency_registry* r) {
    if (r->uuids)
        return true;
    // Defer the slot allocation to try_alloc, which can fail without
    // dispatching an external logger while the registry is locked.
    if (r->epoch.exhausted)
        return false;
    tc_resource_map* uuids = tc_resource_map_new(NULL);
    if (!uuids || !tc_pool_init_rebootstrap(&r->pool, sizeof(void*), 0, &r->epoch)) {
        tc_resource_map_free(uuids);
        return false;
    }
    r->uuids = uuids;
    r->next_uuid = 1;
    return true;
}

// Shutdown is externally serialized, including against pending hooks.
static inline void dependency_shutdown(dependency_registry* r) {
    tc_pool_free(&r->pool);
    tc_resource_map_free(r->uuids);
    r->uuids = NULL;
}

static inline void* dependency_at_locked(const dependency_registry* r, uint32_t index) {
    if (index >= r->pool.capacity || r->pool.states[index] != TC_SLOT_OCCUPIED)
        return NULL;
    return *(void**)tc_pool_get_unchecked(&r->pool, index);
}

static inline void* dependency_get_locked(const dependency_registry* r, tc_handle h) {
    void** slot = tc_pool_get(&r->pool, h);
    return slot ? *slot : NULL;
}

static inline void* dependency_get(dependency_registry* r, tc_handle h, const char* type) {
    dependency_lock(r);
    void* data = dependency_get_locked(r, h);
    const uint32_t generation = h.index < r->pool.capacity ? r->pool.generations[h.index] : h.generation;
    dependency_unlock(r);
    if (type && generation != h.generation)
        tc_log_error("stale resource handle dereference: type=%s index=%u generation=%u current_generation=%u",
                     type,
                     h.index,
                     h.generation,
                     generation);
    return data;
}

static inline tc_handle dependency_lookup_locked(dependency_registry* r, tc_resource_map* map, const char* key) {
    void* packed = map && key ? tc_resource_map_get(map, key) : NULL;
    if (!packed)
        return TC_HANDLE_INVALID;
    const uint32_t i = tc_unpack_index(packed);
    if (!dependency_at_locked(r, i))
        return TC_HANDLE_INVALID;
    return (tc_handle){i, r->pool.generations[i]};
}

static inline tc_handle dependency_find(dependency_registry* r, const char* uuid) {
    dependency_lock(r);
    tc_handle h = dependency_lookup_locked(r, r->uuids, uuid);
    dependency_unlock(r);
    return h;
}

static inline tc_handle
dependency_insert_locked(dependency_registry* r, const char* uuid, void* data, const char** error) {
    tc_handle h = tc_pool_try_alloc(&r->pool, error);
    if (tc_handle_is_invalid(h))
        return h;
    if (!tc_resource_map_add(r->uuids, uuid, tc_pack_index(h.index))) {
        tc_pool_try_free_slot(&r->pool, h);
        *error = "could not index UUID";
        return TC_HANDLE_INVALID;
    }
    *(void**)tc_pool_get(&r->pool, h) = data;
    return h;
}

static inline size_t dependency_count(dependency_registry* r) {
    dependency_lock(r);
    size_t n = r->pool.count - r->retiring;
    dependency_unlock(r);
    return n;
}

static inline bool dependency_add_hook(dependency_registry* r, dependency_destroy_fn cb, void* user) {
    if (!cb)
        return false;
    dependency_lock(r);
    for (size_t i = 0; i < sizeof(r->hooks) / sizeof(*r->hooks); ++i) {
        if (!r->hooks[i].callback) {
            r->hooks[i] = (dependency_hook){.callback = cb, .user = user};
            dependency_unlock(r);
            return true;
        }
    }
    dependency_unlock(r);
    tc_log_error("Dependency destroy-hook table full");
    return false;
}

static inline void dependency_remove_hook(dependency_registry* r, dependency_destroy_fn cb, void* user) {
    dependency_lock(r);
    for (size_t i = 0; i < sizeof(r->hooks) / sizeof(*r->hooks); ++i) {
        dependency_hook* hook = &r->hooks[i];
        if (hook->callback != cb || hook->user != user || hook->removing)
            continue;
        hook->removing = true;
        while (hook->active) {
#ifdef _WIN32
            SleepConditionVariableSRW(&r->idle, &r->mutex, INFINITE, 0);
#else
            pthread_cond_wait(&r->idle, &r->mutex);
#endif
        }
        *hook = (dependency_hook){0};
        break;
    }
    dependency_unlock(r);
}

// Enter locked after validating the final release. Detach first, then run
// hooks unlocked. The old index cannot be reissued during invalidation.
static inline void dependency_retire_and_unlock(dependency_registry* r, tc_handle h, const char* uuid) {
    tc_resource_map_remove(r->uuids, uuid);
    *(void**)tc_pool_get(&r->pool, h) = NULL;
    ++r->retiring;
    for (size_t i = 0; i < sizeof(r->hooks) / sizeof(*r->hooks); ++i) {
        dependency_hook* hook = &r->hooks[i];
        if (!hook->callback || hook->removing)
            continue;
        ++hook->active;
        dependency_unlock(r);
        hook->callback(h.index, hook->user);
        dependency_lock(r);
        if (!--hook->active && hook->removing) {
#ifdef _WIN32
            WakeAllConditionVariable(&r->idle);
#else
            pthread_cond_broadcast(&r->idle);
#endif
        }
    }
    --r->retiring;
    tc_pool_try_free_slot(&r->pool, h);
    dependency_unlock(r);
    if (h.generation == UINT32_MAX)
        tc_log_error("Retired dependency slot %u after handle generation exhaustion", h.index);
}

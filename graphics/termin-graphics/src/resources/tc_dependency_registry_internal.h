#pragma once

// Shader and texture stores have independent hook tables. Each subscription
// is stable while a device is draining or unregistering its callbacks.
#include <tcbase/tc_log.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>
typedef SRWLOCK registry_mutex;
typedef CONDITION_VARIABLE dependency_condition;
#define DEPENDENCY_HOOKS_INIT {SRWLOCK_INIT, CONDITION_VARIABLE_INIT, {0}}
#define REGISTRY_MUTEX_INITIALIZER SRWLOCK_INIT
static inline void registry_lock(registry_mutex* m) {
    AcquireSRWLockExclusive(m);
}
static inline void registry_unlock(registry_mutex* m) {
    ReleaseSRWLockExclusive(m);
}
#else
#include <pthread.h>
typedef pthread_mutex_t registry_mutex;
typedef pthread_cond_t dependency_condition;
#define DEPENDENCY_HOOKS_INIT {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, {0}}
#define REGISTRY_MUTEX_INITIALIZER PTHREAD_MUTEX_INITIALIZER
static inline void registry_lock(registry_mutex* m) {
    pthread_mutex_lock(m);
}
static inline void registry_unlock(registry_mutex* m) {
    pthread_mutex_unlock(m);
}
#endif


typedef void (*dependency_destroy_fn)(uint32_t index, uint32_t generation, uint32_t version, void* user);
typedef struct dependency_hook {
    dependency_destroy_fn callback;
    void* user;
    unsigned active;
    bool removing;
} dependency_hook;

typedef struct dependency_hooks {
    registry_mutex mutex;
    dependency_condition idle;
    dependency_hook hooks[16];
} dependency_hooks;

static inline bool dependency_add_hook(dependency_hooks* r, dependency_destroy_fn cb, void* user) {
    if (!cb)
        return false;
    registry_lock(&r->mutex);
    for (size_t i = 0; i < sizeof(r->hooks) / sizeof(*r->hooks); ++i) {
        if (!r->hooks[i].callback) {
            r->hooks[i] = (dependency_hook){.callback = cb, .user = user};
            registry_unlock(&r->mutex);
            return true;
        }
    }
    registry_unlock(&r->mutex);
    tc_log_error("Dependency destroy-hook table full");
    return false;
}

static inline void dependency_remove_hook(dependency_hooks* r, dependency_destroy_fn cb, void* user) {
    registry_lock(&r->mutex);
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
    registry_unlock(&r->mutex);
}

// Calls run unlocked, possibly after the registry has reused the slot.
static inline void dependency_notify(dependency_hooks* r, uint32_t index, uint32_t generation, uint32_t version) {
    registry_lock(&r->mutex);
    for (size_t i = 0; i < sizeof(r->hooks) / sizeof(*r->hooks); ++i) {
        dependency_hook* hook = &r->hooks[i];
        if (!hook->callback || hook->removing)
            continue;
        ++hook->active;
        registry_unlock(&r->mutex);
        hook->callback(index, generation, version, hook->user);
        registry_lock(&r->mutex);
        if (!--hook->active && hook->removing) {
#ifdef _WIN32
            WakeAllConditionVariable(&r->idle);
#else
            pthread_cond_broadcast(&r->idle);
#endif
        }
    }
    registry_unlock(&r->mutex);
}

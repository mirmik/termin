#pragma once
#include <tgfx/resources/tc_mesh_registry.h>
#include <stdatomic.h>

#ifdef _WIN32
#include <windows.h>
typedef SRWLOCK mesh_mutex;
#define MESH_MUTEX_INITIALIZER SRWLOCK_INIT
static inline void mesh_lock(mesh_mutex* m) {
    AcquireSRWLockExclusive(m);
}
static inline void mesh_unlock(mesh_mutex* m) {
    ReleaseSRWLockExclusive(m);
}
static inline bool mesh_mutex_init(mesh_mutex* m) {
    InitializeSRWLock(m);
    return true;
}
static inline void mesh_mutex_destroy(mesh_mutex* m) {
    (void)m;
}
#else
#include <pthread.h>
typedef pthread_mutex_t mesh_mutex;
#define MESH_MUTEX_INITIALIZER PTHREAD_MUTEX_INITIALIZER
static inline void mesh_lock(mesh_mutex* m) {
    pthread_mutex_lock(m);
}
static inline void mesh_unlock(mesh_mutex* m) {
    pthread_mutex_unlock(m);
}
static inline bool mesh_mutex_init(mesh_mutex* m) {
    return pthread_mutex_init(m, NULL) == 0;
}
static inline void mesh_mutex_destroy(mesh_mutex* m) {
    pthread_mutex_destroy(m);
}
#endif

typedef struct tc_mesh_query_cache {
    _Atomic uint32_t refs;
    mesh_mutex mutex;
    struct tc_mesh_bounds_cache_entry* entries;
    tc_aabbf* ray_blocks;
    size_t count;
    bool initialized;
} tc_mesh_query_cache;

void tc_mesh_free_bounds_entries(tc_mesh_query_cache* cache);

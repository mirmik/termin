#pragma once
#include <stdatomic.h>
#include <tcbase/tc_resource_store.h>
#include <tgfx/resources/tc_shader_registry.h>

#ifdef _WIN32
#include <windows.h>
typedef SRWLOCK shader_mutex;
#define SHADER_MUTEX_INITIALIZER SRWLOCK_INIT
static inline void shader_lock(shader_mutex* m) {
    AcquireSRWLockExclusive(m);
}
static inline void shader_unlock(shader_mutex* m) {
    ReleaseSRWLockExclusive(m);
}
#else
#include <pthread.h>
typedef pthread_mutex_t shader_mutex;
#define SHADER_MUTEX_INITIALIZER PTHREAD_MUTEX_INITIALIZER
static inline void shader_lock(shader_mutex* m) {
    pthread_mutex_lock(m);
}
static inline void shader_unlock(shader_mutex* m) {
    pthread_mutex_unlock(m);
}
#endif

// Private protocol for atomic program + phase publication. A prepared shader
// belongs to the caller until successful commit. Restore it on any rejection.
bool tc_shader_prepare_publication(tc_shader* edit,
                                   tc_resource_publication* out,
                                   const tc_resource_snapshot** retained);
void tc_shader_restore_edit(tc_shader* edit);
tc_resource_publication tc_shader_validate_version(const tc_shader* data);

bool tc_shader_targets(const tc_shader* edit, tc_handle h, uint32_t expected);

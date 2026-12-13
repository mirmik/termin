#include "tc_pool_internal.h"
#include <tcbase/tc_log.h>
#include <tcbase/tc_registry_utils.h>
#include <tcbase/tc_resource_store.h>
#include <tcbase/tc_uuid.h>

#ifdef _WIN32
#include <windows.h>
typedef SRWLOCK store_mutex;
static bool mutex_init(store_mutex* m) {
    InitializeSRWLock(m);
    return true;
}
static void mutex_destroy(store_mutex* m) {
    (void)m;
}
static void lock(store_mutex* m) {
    AcquireSRWLockExclusive(m);
}
static void unlock(store_mutex* m) {
    ReleaseSRWLockExclusive(m);
}
#else
#include <pthread.h>
typedef pthread_mutex_t store_mutex;
static bool mutex_init(store_mutex* m) {
    return pthread_mutex_init(m, NULL) == 0;
}
static void mutex_destroy(store_mutex* m) {
    pthread_mutex_destroy(m);
}
static void lock(store_mutex* m) {
    pthread_mutex_lock(m);
}
static void unlock(store_mutex* m) {
    pthread_mutex_unlock(m);
}
#endif

// Records move with tc_pool. Only indices and generation handles escape a
// pool operation. Snapshot storage is independent of the record and its UUID.
typedef struct resource_record {
    char uuid[TC_UUID_SIZE];
    uint32_t owners;
    tc_resource_snapshot* current;
} resource_record;

struct tc_resource_snapshot {
    tc_resource_store* store;
    uint64_t version;
    void* data;
    uint32_t refs;
};

struct tc_resource_store {
    store_mutex mutex; // protects both counts, the UUID map, pool and current
    tc_pool records;
    tc_resource_map* by_uuid;
    tc_resource_free_fn dispose;
    size_t live_versions;
};

tc_resource_store* tc_resource_store_create(tc_pool_generation_epoch* epoch, tc_resource_free_fn dispose) {
    if (!epoch || !dispose) {
        tc_log_error("[resource_store] generation epoch and payload disposer required");
        return NULL;
    }
    tc_resource_store* store = calloc(1, sizeof(*store));
    if (!store || !mutex_init(&store->mutex)) {
        free(store);
        tc_log_error("[resource_store] failed to allocate store or initialize mutex");
        return NULL;
    }
    store->dispose = dispose;
    store->by_uuid = tc_resource_map_new(NULL);
    if (!store->by_uuid || !tc_pool_init_rebootstrap(&store->records, sizeof(resource_record), 0, epoch)) {
        tc_resource_map_free(store->by_uuid);
        mutex_destroy(&store->mutex);
        free(store);
        tc_log_error("[resource_store] failed to initialize registry");
        return NULL;
    }
    return store;
}

bool tc_resource_store_destroy(tc_resource_store* store) {
    if (!store)
        return true;
    if (store->records.count || store->live_versions) {
        tc_log_error("[resource_store] cannot destroy with %u live records and %zu live versions",
                     store->records.count,
                     store->live_versions);
        return false;
    }
    tc_resource_map_free(store->by_uuid);
    tc_pool_free(&store->records);
    mutex_destroy(&store->mutex);
    free(store);
    return true;
}

static tc_handle find_locked(tc_resource_store* store, const char* uuid) {
    void* packed = tc_resource_map_get(store->by_uuid, uuid);
    if (!packed)
        return TC_HANDLE_INVALID;
    uint32_t index = tc_unpack_index(packed);
    return (tc_handle){index, store->records.generations[index]};
}

tc_handle tc_resource_store_find(tc_resource_store* store, const char* uuid) {
    lock(&store->mutex);
    tc_handle h = find_locked(store, uuid);
    unlock(&store->mutex);
    return h;
}

static bool retain_locked(resource_record* record) {
    if (!record || record->owners == UINT32_MAX)
        return false;
    ++record->owners;
    return true;
}

tc_handle tc_resource_store_declare(tc_resource_store* store, const char* uuid) {
    if (!uuid || !*uuid || strlen(uuid) >= TC_UUID_SIZE) {
        tc_log_error("[resource_store] invalid UUID");
        return TC_HANDLE_INVALID;
    }
    const char* error = NULL;
    lock(&store->mutex);
    tc_handle h = find_locked(store, uuid);
    if (!tc_handle_is_invalid(h)) {
        if (!retain_locked(tc_pool_get(&store->records, h)))
            error = "owner count exhausted";
    } else {
        h = tc_pool_try_alloc(&store->records, &error);
        if (!tc_handle_is_invalid(h)) {
            resource_record* record = tc_pool_get(&store->records, h);
            memcpy(record->uuid, uuid, strlen(uuid) + 1);
            record->owners = 1;
            if (!tc_resource_map_add(store->by_uuid, uuid, tc_pack_index(h.index))) {
                tc_pool_try_free_slot(&store->records, h);
                error = "could not index UUID";
            }
        }
    }
    unlock(&store->mutex);
    if (error) {
        tc_log_error("[resource_store] declare '%s': %s", uuid, error);
        return TC_HANDLE_INVALID;
    }
    return h;
}

bool tc_resource_store_acquire(tc_resource_store* store, tc_handle h) {
    lock(&store->mutex);
    resource_record* record = tc_pool_get(&store->records, h);
    bool acquired = retain_locked(record);
    const bool exhausted = record && !acquired;
    unlock(&store->mutex);
    if (exhausted)
        tc_log_error("[resource_store] owner count exhausted");
    return acquired;
}

static bool unpublish_locked(tc_resource_store* store, tc_handle h, const resource_record* record) {
    return record && tc_handle_eq(find_locked(store, record->uuid), h) &&
           tc_resource_map_remove(store->by_uuid, record->uuid);
}

bool tc_resource_store_unpublish(tc_resource_store* store, tc_handle h) {
    lock(&store->mutex);
    bool removed = unpublish_locked(store, h, tc_pool_get(&store->records, h));
    unlock(&store->mutex);
    return removed;
}

bool tc_resource_store_release(tc_resource_store* store, tc_handle h) {
    tc_resource_snapshot* detached = NULL;
    bool retired = false;
    lock(&store->mutex);
    resource_record* record = tc_pool_get(&store->records, h);
    if (!record) {
        unlock(&store->mutex);
        tc_log_error("[resource_store] invalid release (%u,%u)", h.index, h.generation);
        return false;
    }
    if (--record->owners == 0) {
        unpublish_locked(store, h, record);
        detached = record->current;
        tc_pool_try_free_slot(&store->records, h);
        retired = h.generation == UINT32_MAX;
    }
    unlock(&store->mutex);
    if (retired)
        tc_log_error("[resource_store] retired slot %u after handle generation exhaustion", h.index);
    tc_resource_snapshot_release(detached);
    return true;
}

bool tc_resource_store_publish(tc_resource_store* store, tc_handle h, uint64_t expected_version, void* payload) {
    if (!payload || expected_version == UINT64_MAX) {
        tc_log_error("[resource_store] missing payload or version exhausted");
        return false;
    }
    tc_resource_snapshot* next = malloc(sizeof(*next));
    if (!next) {
        tc_log_error("[resource_store] snapshot allocation failed");
        return false;
    }
    *next = (tc_resource_snapshot){store, expected_version + 1, payload, 1};
    lock(&store->mutex);
    resource_record* record = tc_pool_get(&store->records, h);
    if (!record || !tc_handle_eq(find_locked(store, record->uuid), h) ||
        (record->current ? record->current->version : 0) != expected_version) {
        unlock(&store->mutex);
        free(next);
        tc_log_warn("[resource_store] rejected stale publication (%u,%u)", h.index, h.generation);
        return false;
    }
    tc_resource_snapshot* previous = record->current;
    record->current = next;
    ++store->live_versions;
    unlock(&store->mutex);
    tc_resource_snapshot_release(previous);
    return true;
}

const tc_resource_snapshot* tc_resource_store_read(tc_resource_store* store, tc_handle h) {
    lock(&store->mutex);
    resource_record* record = tc_pool_get(&store->records, h);
    tc_resource_snapshot* snapshot = record ? record->current : NULL;
    if (snapshot) {
        if (snapshot->refs == UINT32_MAX) {
            unlock(&store->mutex);
            tc_log_error("[resource_store] snapshot reference count exhausted");
            return NULL;
        }
        ++snapshot->refs;
    }
    unlock(&store->mutex);
    return snapshot;
}

uint64_t tc_resource_snapshot_version(const tc_resource_snapshot* snapshot) {
    return snapshot ? snapshot->version : 0;
}

const void* tc_resource_snapshot_data(const tc_resource_snapshot* snapshot) {
    return snapshot ? snapshot->data : NULL;
}

void tc_resource_snapshot_release(const tc_resource_snapshot* snapshot) {
    if (!snapshot)
        return;
    tc_resource_snapshot* owned = (tc_resource_snapshot*)snapshot;
    tc_resource_store* store = owned->store;
    lock(&store->mutex);
    const bool last = --owned->refs == 0;
    unlock(&store->mutex);
    if (last) {
        store->dispose(owned->data);
        free(owned);
        lock(&store->mutex);
        --store->live_versions;
        unlock(&store->mutex);
    }
}

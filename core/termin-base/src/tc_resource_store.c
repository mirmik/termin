#include <tcbase/tc_log.h>
#include <tcbase/tc_pool.h>
#include <tcbase/tc_registry_utils.h>
#include <tcbase/tc_resource_store.h>
#include <tcbase/tc_string.h>
#include <tcbase/tc_uuid.h>
#include "resource_store_internal.h"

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
typedef struct resource_alias {
    struct resource_alias* next;
    char uuid[TC_UUID_SIZE];
} resource_alias;

typedef struct resource_record {
    resource_alias* aliases;
    const char* name;
    bool loading;
    bool pinned;
    char uuid[TC_UUID_SIZE];
    uint32_t owners;
    tc_resource_snapshot* current;
} resource_record;

struct tc_resource_snapshot {
    tc_resource_store* store;
    uint64_t version;
    void* data;
    uint32_t refs;
    tc_resource_snapshot* next_closed;
};

struct tc_resource_store {
    store_mutex mutex; // protects both counts, the UUID map, pool and current
    tc_pool records;
    tc_resource_map* by_uuid;
    tc_resource_free_fn dispose;
    size_t live_versions;
    size_t requests;
    bool closed;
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
    if (store->records.count || store->live_versions || store->requests) {
        tc_log_error("[resource_store] cannot destroy with %u records, %zu versions and %zu requests",
                     store->records.count,
                     store->live_versions,
                     store->requests);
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
    if (!uuid)
        return TC_HANDLE_INVALID;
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
    return tc_resource_store_declare_named(store, uuid, NULL, false);
}

tc_handle
tc_resource_store_declare_named(tc_resource_store* store, const char* uuid, const char* name, bool exclusive) {
    if (!uuid || !*uuid || strlen(uuid) >= TC_UUID_SIZE) {
        tc_log_error("[resource_store] invalid UUID");
        return TC_HANDLE_INVALID;
    }
    const char* interned = name && *name ? tc_intern_string(name) : NULL;
    if (name && *name && !interned)
        return TC_HANDLE_INVALID;
    const char* error = NULL;
    lock(&store->mutex);
    tc_handle h = find_locked(store, uuid);
    if (!tc_handle_is_invalid(h)) {
        resource_record* record = tc_pool_get(&store->records, h);
        if (exclusive)
            error = "UUID already exists";
        else if (!retain_locked(record))
            error = "owner count exhausted";
        else if (interned && strcmp(record->uuid, uuid) == 0)
            record->name = interned;
    } else {
        h = tc_pool_try_alloc(&store->records, &error);
        if (!tc_handle_is_invalid(h)) {
            resource_record* record = tc_pool_get(&store->records, h);
            memcpy(record->uuid, uuid, strlen(uuid) + 1);
            record->owners = 1;
            record->name = interned;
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

bool tc_resource_store_begin_request(tc_resource_store* store, tc_handle h) {
    lock(&store->mutex);
    bool ok = !store->closed && store->requests != SIZE_MAX && retain_locked(tc_pool_get(&store->records, h));
    if (ok)
        ++store->requests;
    unlock(&store->mutex);
    return ok;
}

// The last request or retained snapshot can outlive a detached registry.
static void unlock_and_finish_if_closed(tc_resource_store* store) {
    const bool finished = store->closed && !store->requests && !store->live_versions;
    unlock(&store->mutex);
    if (finished) {
        mutex_destroy(&store->mutex);
        free(store);
    }
}

static bool unpublish_locked(tc_resource_store* store, tc_handle h, resource_record* record) {
    if (!record || !tc_handle_eq(find_locked(store, record->uuid), h))
        return false;
    while (record->aliases) {
        resource_alias* alias = record->aliases;
        record->aliases = alias->next;
        tc_resource_map_remove(store->by_uuid, alias->uuid);
        free(alias);
    }
    return tc_resource_map_remove(store->by_uuid, record->uuid);
}

bool tc_resource_store_unpublish(tc_resource_store* store, tc_handle h) {
    lock(&store->mutex);
    bool removed = unpublish_locked(store, h, tc_pool_get(&store->records, h));
    unlock(&store->mutex);
    return removed;
}

bool tc_resource_store_pin(tc_resource_store* store, tc_handle h) {
    lock(&store->mutex);
    resource_record* record = tc_pool_get(&store->records, h);
    const bool live = record && tc_handle_eq(find_locked(store, record->uuid), h);
    const bool ok = live && (record->pinned || retain_locked(record));
    if (ok)
        record->pinned = true;
    unlock(&store->mutex);
    if (live && !ok)
        tc_log_error("[resource_store] owner count exhausted");
    return ok;
}

typedef enum { OWNER_EXTERNAL, OWNER_REQUEST, OWNER_REGISTRY_PIN } owner_kind;

static bool release_owner(tc_resource_store* store, tc_handle h, owner_kind owner) {
    tc_resource_snapshot* detached = NULL;
    bool retired = false;
    const bool destroy_pin = owner == OWNER_REGISTRY_PIN;
    lock(&store->mutex);
    if (owner == OWNER_REQUEST) {
        --store->requests;
        if (store->closed) {
            unlock_and_finish_if_closed(store);
            return true;
        }
    }
    resource_record* record = tc_pool_get(&store->records, h);
    if (!record) {
        // Old snapshots can own dependency records from an earlier bootstrap.
        // close already invalidated those owners. Never touch the new epoch.
        const bool previous_epoch = h.generation && h.generation < store->records.initial_generation;
        unlock(&store->mutex);
        if (!previous_epoch && !destroy_pin)
            tc_log_error("[resource_store] invalid release (%u,%u)", h.index, h.generation);
        return false;
    }
    const bool only_pin = record->pinned && record->owners == 1;
    if (destroy_pin != only_pin) {
        unlock(&store->mutex);
        if (!destroy_pin)
            tc_log_error("[resource_store] cannot release registry pin as an external owner");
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

bool tc_resource_store_release(tc_resource_store* store, tc_handle h) {
    return release_owner(store, h, OWNER_EXTERNAL);
}

void tc_resource_store_end_request(tc_resource_store* store, tc_handle h) {
    release_owner(store, h, OWNER_REQUEST);
}

bool tc_resource_store_destroy_pinned(tc_resource_store* store, tc_handle h) {
    return release_owner(store, h, OWNER_REGISTRY_PIN);
}

bool tc_resource_store_publish(tc_resource_store* store, tc_handle h, uint64_t expected_version, void* payload) {
    return tc_resource_store_publish_named(store, h, expected_version, payload, NULL, NULL);
}

bool tc_resource_store_name_declaration(tc_resource_store* store, tc_handle h, const char* name) {
    const char* interned = name ? tc_intern_string(name) : NULL;
    if (!interned)
        return false;
    lock(&store->mutex);
    resource_record* record = tc_pool_get(&store->records, h);
    const bool empty = record && !record->current && tc_handle_eq(find_locked(store, record->uuid), h);
    if (empty)
        record->name = interned;
    unlock(&store->mutex);
    return empty;
}

bool tc_resource_store_publish_named(tc_resource_store* store,
                                     tc_handle h,
                                     uint64_t expected_version,
                                     void* payload,
                                     const char* name,
                                     const tc_resource_snapshot** backlink) {
    return tc_resource_store_publish_and_read(store, h, expected_version, payload, name, backlink, NULL);
}

bool tc_resource_store_publish_and_read(tc_resource_store* store,
                                        tc_handle h,
                                        uint64_t expected_version,
                                        void* payload,
                                        const char* name,
                                        const tc_resource_snapshot** backlink,
                                        const tc_resource_snapshot** retained) {
    if (!payload) {
        tc_log_error("[resource_store] missing payload");
        if (retained)
            *retained = NULL;
        return false;
    }
    const tc_resource_publication item = {store, h, expected_version, payload, name, backlink, retained};
    return tc_resource_store_publish_batch(&item, 1);
}

typedef struct publication_slot {
    const tc_resource_publication* item;
    const char* name;
    tc_resource_snapshot* next;
    tc_resource_snapshot* previous;
    resource_record* record; // only valid under the locks
} publication_slot;

// Use a single lock order across stores, regardless of descriptor order.
static int publication_order(const void* a, const void* b) {
    const tc_resource_publication* x = ((const publication_slot*)a)->item;
    const tc_resource_publication* y = ((const publication_slot*)b)->item;
    if (x->store != y->store)
        return (uintptr_t)x->store < (uintptr_t)y->store ? -1 : 1;
    return (x->handle.index > y->handle.index) - (x->handle.index < y->handle.index);
}

bool tc_resource_store_publish_batch(const tc_resource_publication* items, size_t count) {
    if (!items || count == 0)
        return false;
    for (size_t i = 0; i < count; ++i)
        if (items[i].retained)
            *items[i].retained = NULL;
    publication_slot single = {0};
    publication_slot* slots = count == 1 ? &single : calloc(count, sizeof(*slots));
    if (!slots) {
        tc_log_error("[resource_store] batch allocation failed");
        return false;
    }
    bool ok = false;
    for (size_t i = 0; i < count; ++i) {
        const tc_resource_publication* item = &items[i];
        slots[i].item = item;
        if (!item->store || (!item->payload && (item->backlink || item->retained || item->name)) ||
            (item->payload && item->expected_version == UINT64_MAX)) {
            tc_log_error("[resource_store] invalid publication or version exhausted");
            goto cleanup;
        }
        if (!item->payload)
            continue;
        if (item->name && !(slots[i].name = tc_intern_string(item->name)))
            goto cleanup;
        slots[i].next = malloc(sizeof(tc_resource_snapshot));
        if (!slots[i].next) {
            tc_log_error("[resource_store] snapshot allocation failed");
            goto cleanup;
        }
        *slots[i].next = (tc_resource_snapshot){
            item->store, item->expected_version + 1, item->payload, item->retained ? 2u : 1u, NULL};
    }
    if (count > 1)
        qsort(slots, count, sizeof(*slots), publication_order);
    for (size_t i = 0; i < count; ++i)
        if (i == 0 || slots[i - 1].item->store != slots[i].item->store)
            lock(&slots[i].item->store->mutex);
    for (size_t i = 0; i < count; ++i) {
        const tc_resource_publication* item = slots[i].item;
        resource_record* record = tc_pool_get(&item->store->records, item->handle);
        if (!record || !tc_handle_eq(find_locked(item->store, record->uuid), item->handle) ||
            tc_resource_snapshot_version(record->current) != item->expected_version ||
            (i && publication_order(&slots[i - 1], &slots[i]) == 0))
            goto unlock_all;
        slots[i].record = record;
    }
    for (size_t i = 0; i < count; ++i) {
        publication_slot* slot = &slots[i];
        if (!slot->next)
            continue;
        const tc_resource_publication* item = slot->item;
        slot->previous = slot->record->current;
        if (item->backlink)
            *item->backlink = slot->next;
        if (item->retained)
            *item->retained = slot->next;
        if (slot->name)
            slot->record->name = slot->name;
        slot->record->current = slot->next;
        ++item->store->live_versions;
    }
    ok = true;
unlock_all:
    for (size_t i = count; i > 0; --i)
        if (i == 1 || slots[i - 2].item->store != slots[i - 1].item->store)
            unlock(&slots[i - 1].item->store->mutex);
    if (!ok)
        tc_log_warn("[resource_store] rejected stale or duplicate publication (%u,%u)",
                    items[0].handle.index,
                    items[0].handle.generation);
cleanup:
    for (size_t i = 0; i < count; ++i) {
        if (ok)
            tc_resource_snapshot_release(slots[i].previous);
        else
            free(slots[i].next);
    }
    if (count > 1)
        free(slots);
    return ok;
}

const tc_resource_snapshot* tc_resource_store_read(tc_resource_store* store, tc_handle h) {
    const tc_resource_snapshot* held;
    tc_resource_store_read_info(store, h, NULL, &held);
    return held;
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
        unlock_and_finish_if_closed(store);
    }
}

bool tc_resource_snapshot_retain(const tc_resource_snapshot* snapshot) {
    if (!snapshot)
        return false;
    tc_resource_snapshot* owned = (tc_resource_snapshot*)snapshot;
    lock(&owned->store->mutex);
    bool ok = owned->refs < UINT32_MAX;
    if (ok)
        ++owned->refs;
    unlock(&owned->store->mutex);
    if (!ok)
        tc_log_error("[resource_store] snapshot reference count exhausted");
    return ok;
}

bool tc_resource_store_alias(tc_resource_store* store, tc_handle h, const char* uuid) {
    const size_t length = uuid ? strlen(uuid) : 0;
    if (!length || length >= TC_UUID_SIZE) {
        tc_log_error("[resource_store] invalid alias");
        return false;
    }
    lock(&store->mutex);
    resource_record* record = tc_pool_get(&store->records, h);
    tc_handle existing = find_locked(store, uuid);
    bool ok = record && tc_handle_eq(find_locked(store, record->uuid), h);
    if (ok && tc_handle_is_invalid(existing)) {
        resource_alias* alias = malloc(sizeof(*alias));
        ok = alias && tc_resource_map_add(store->by_uuid, uuid, tc_pack_index(h.index));
        if (ok) {
            memcpy(alias->uuid, uuid, length + 1);
            alias->next = record->aliases;
            record->aliases = alias;
        } else {
            free(alias);
        }
    } else {
        ok = ok && tc_handle_eq(existing, h);
    }
    unlock(&store->mutex);
    if (!ok)
        tc_log_error("[resource_store] failed to register alias '%s' for (%u,%u)", uuid, h.index, h.generation);
    return ok;
}

bool tc_resource_store_info(tc_resource_store* store, tc_handle h, tc_resource_record_info* out) {
    return tc_resource_store_read_info(store, h, out, NULL);
}

bool tc_resource_store_read_info(tc_resource_store* store,
                                 tc_handle h,
                                 tc_resource_record_info* out,
                                 const tc_resource_snapshot** snapshot) {
    lock(&store->mutex);
    resource_record* record = tc_pool_get(&store->records, h);
    bool found = record != NULL;
    if (snapshot) {
        *snapshot = NULL;
        if (record && record->current) {
            if (record->current->refs == UINT32_MAX) {
                unlock(&store->mutex);
                tc_log_error("[resource_store] snapshot reference count exhausted");
                return false;
            }
            ++record->current->refs;
            *snapshot = record->current;
        }
    }
    if (record && out) {
        out->handle = h;
        memcpy(out->uuid, record->uuid, sizeof(out->uuid));
        out->name = record->name;
        out->owners = record->owners;
        out->version = tc_resource_snapshot_version(record->current);
        out->published = tc_handle_eq(find_locked(store, record->uuid), h);
        out->loading = record->loading;
    }
    unlock(&store->mutex);
    return found;
}

tc_handle tc_resource_store_find_name(tc_resource_store* store, const char* name) {
    if (!name)
        return TC_HANDLE_INVALID;
    tc_handle result = TC_HANDLE_INVALID;
    lock(&store->mutex);
    for (uint32_t i = 0; i < store->records.capacity; ++i) {
        if (store->records.states[i] != TC_SLOT_OCCUPIED)
            continue;
        resource_record* record = tc_pool_get_unchecked(&store->records, i);
        if (record->name && strcmp(record->name, name) == 0 &&
            tc_resource_map_get(store->by_uuid, record->uuid) == tc_pack_index(i)) {
            result = (tc_handle){i, store->records.generations[i]};
            break;
        }
    }
    unlock(&store->mutex);
    return result;
}

size_t tc_resource_store_count(tc_resource_store* store) {
    lock(&store->mutex);
    size_t count = store->records.count;
    unlock(&store->mutex);
    return count;
}

void tc_resource_store_free_handles(tc_handle* handles) {
    free(handles);
}

tc_handle* tc_resource_store_handles(tc_resource_store* store, size_t* count) {
    *count = 0;
    lock(&store->mutex);
    size_t n = store->records.count;
    tc_handle* handles = n ? calloc(n, sizeof(*handles)) : NULL;
    if (handles) {
        for (uint32_t i = 0; i < store->records.capacity; ++i) {
            if (store->records.states[i] == TC_SLOT_OCCUPIED)
                handles[(*count)++] = (tc_handle){i, store->records.generations[i]};
        }
    }
    unlock(&store->mutex);
    if (n && !handles)
        tc_log_error("[resource_store] cannot allocate handle list");
    return handles;
}

bool tc_resource_store_begin_load(tc_resource_store* store, tc_handle h, char uuid[TC_UUID_SIZE]) {
    lock(&store->mutex);
    resource_record* record = tc_pool_get(&store->records, h);
    bool ok = record && !record->current && !record->loading && tc_handle_eq(find_locked(store, record->uuid), h);
    if (ok) {
        record->loading = true;
        memcpy(uuid, record->uuid, TC_UUID_SIZE);
    }
    unlock(&store->mutex);
    return ok;
}

bool tc_resource_store_end_load(tc_resource_store* store, tc_handle h) {
    lock(&store->mutex);
    resource_record* record = tc_pool_get(&store->records, h);
    bool ok = record && record->loading && record->current && tc_handle_eq(find_locked(store, record->uuid), h);
    if (record)
        record->loading = false;
    unlock(&store->mutex);
    return ok;
}

void tc_resource_store_close(tc_resource_store* store) {
    if (!store)
        return;
    // The registry has detached this store. Advance the epoch before any
    // disposer can reenter and bootstrap a new registry.
    tc_resource_snapshot* detached = NULL;
    tc_pool old = store->records;
    memset(&store->records, 0, sizeof(store->records));
    for (uint32_t i = 0; i < old.capacity; ++i) {
        if (old.states[i] != TC_SLOT_OCCUPIED)
            continue;
        resource_record* record = tc_pool_get_unchecked(&old, i);
        if (record->current) {
            record->current->next_closed = detached;
            detached = record->current;
        }
        while (record->aliases) {
            resource_alias* alias = record->aliases;
            record->aliases = alias->next;
            free(alias);
        }
    }
    tc_resource_map_free(store->by_uuid);
    store->by_uuid = NULL;
    tc_pool_free(&old);
    while (detached) {
        tc_resource_snapshot* next = detached->next_closed;
        tc_resource_snapshot_release(detached);
        detached = next;
    }
    lock(&store->mutex);
    store->closed = true;
    unlock_and_finish_if_closed(store);
}

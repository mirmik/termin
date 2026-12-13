// One typed registry owns one store. Handles are scoped to that store.
#pragma once

#include <tcbase/tc_pool.h>
#include <tcbase/tc_resource_map.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tc_resource_store tc_resource_store;
typedef struct tc_resource_snapshot tc_resource_snapshot;

// Keep a zero-initialized epoch across successive lifetimes of the same
// registry. The disposer owns the entire payload, may reenter the store,
// and runs on the last releaser, outside the store lock.
TCBASE_API tc_resource_store* tc_resource_store_create(tc_pool_generation_epoch* epoch, tc_resource_free_fn dispose);
// Serialize teardown against all calls. Fails without destroying the store
// while any record, detached version or running disposer still exists.
TCBASE_API bool tc_resource_store_destroy(tc_resource_store* store);

// Declare returns one strong reference even when the UUID already exists.
// Find is a weak lookup. Acquire validates and retains in one operation.
TCBASE_API tc_handle tc_resource_store_declare(tc_resource_store* store, const char* uuid);
TCBASE_API tc_handle tc_resource_store_find(tc_resource_store* store, const char* uuid);
TCBASE_API bool tc_resource_store_acquire(tc_resource_store* store, tc_handle handle);
// True means one reference was released. The last release retires the record.
TCBASE_API bool tc_resource_store_release(tc_resource_store* store, tc_handle handle);
// Detach from discovery and reject late publications. Existing owners can
// still read the last version. This does not consume a strong reference.
TCBASE_API bool tc_resource_store_unpublish(tc_resource_store* store, tc_handle handle);

// Compare with the version used to prepare the update (0 for first load).
// Success transfers exclusive ownership of a fresh immutable payload to the
// store. On failure it remains with the caller. Never pass a borrowed payload.
TCBASE_API bool
tc_resource_store_publish(tc_resource_store* store, tc_handle handle, uint64_t expected_version, void* payload);
// No loading or waiting for a provider. NULL if the handle is stale or no
// data has been published. Each successful read must be released once.
TCBASE_API const tc_resource_snapshot* tc_resource_store_read(tc_resource_store* store, tc_handle handle);
TCBASE_API uint64_t tc_resource_snapshot_version(const tc_resource_snapshot* snapshot);
TCBASE_API const void* tc_resource_snapshot_data(const tc_resource_snapshot* snapshot);
TCBASE_API void tc_resource_snapshot_release(const tc_resource_snapshot* snapshot);

#ifdef __cplusplus
}
#endif

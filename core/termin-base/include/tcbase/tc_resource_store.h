// One typed registry owns one store. Handles are scoped to that store.
#pragma once

#include <tcbase/tc_pool.h>
#include <tcbase/tc_resource_map.h>
#include <tcbase/tc_uuid.h>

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

// Process shutdown only, externally serialized. Invalidate all records even
// when language wrappers outlive the registry epoch. Detached snapshots keep
// the closed store alive until their last release.
TCBASE_API void tc_resource_store_close(tc_resource_store* store);

typedef struct tc_resource_record_info {
    tc_handle handle;
    char uuid[TC_UUID_SIZE];
    const char* name; // interned, valid until process string cleanup
    uint64_t version;
    uint32_t owners;
    bool published;
    bool loading;
} tc_resource_record_info;

TCBASE_API bool tc_resource_store_info(tc_resource_store* store, tc_handle h, tc_resource_record_info* out);
// Obtain metadata and an optional retained current version atomically.
// True with *snapshot == NULL denotes a live, empty declaration.
TCBASE_API bool tc_resource_store_read_info(tc_resource_store* store,
                                            tc_handle h,
                                            tc_resource_record_info* out,
                                            const tc_resource_snapshot** snapshot);
TCBASE_API size_t tc_resource_store_count(tc_resource_store* store);
TCBASE_API tc_handle* tc_resource_store_handles(tc_resource_store* store, size_t* count);
TCBASE_API void tc_resource_store_free_handles(tc_handle* handles);
TCBASE_API tc_handle tc_resource_store_find_name(tc_resource_store* store, const char* name);
TCBASE_API bool tc_resource_store_alias(tc_resource_store* store, tc_handle h, const char* uuid);
// Redeclaring the canonical UUID may update its catalog label independently
// of the name stored inside a publication. Aliases cannot rename the record.
TCBASE_API tc_handle tc_resource_store_declare_named(tc_resource_store* store,
                                                     const char* uuid,
                                                     const char* name,
                                                     bool exclusive);
// Update catalog metadata only while this exact declaration is still empty.
TCBASE_API bool tc_resource_store_name_declaration(tc_resource_store* store, tc_handle h, const char* name);
// Claim the synchronous first load only for a published, empty, idle record.
// Finish clears the claim and checks identity, publication and resident data.
TCBASE_API bool tc_resource_store_begin_load(tc_resource_store* store, tc_handle h, char uuid[TC_UUID_SIZE]);
TCBASE_API bool tc_resource_store_end_load(tc_resource_store* store, tc_handle h);

// Declare returns one strong reference even when the UUID already exists.
// Find is a weak lookup. Acquire validates and retains in one operation.
TCBASE_API tc_handle tc_resource_store_declare(tc_resource_store* store, const char* uuid);
TCBASE_API tc_handle tc_resource_store_find(tc_resource_store* store, const char* uuid);
TCBASE_API bool tc_resource_store_acquire(tc_resource_store* store, tc_handle handle);
// True means one reference was released. The last release retires the record.
// Optional, idempotent registry ownership for process-lifetime resources.
// Only the registry may drop this reference, and only when it is the last
// owner. close() invalidates pins along with all other record references.
TCBASE_API bool tc_resource_store_pin(tc_resource_store* store, tc_handle handle);
TCBASE_API bool tc_resource_store_destroy_pinned(tc_resource_store* store, tc_handle handle);
TCBASE_API bool tc_resource_store_release(tc_resource_store* store, tc_handle handle);
// Detach from discovery and reject late publications. Existing owners can
// still read the last version. This does not consume a strong reference.
TCBASE_API bool tc_resource_store_unpublish(tc_resource_store* store, tc_handle handle);

// Compare with the version used to prepare the update (0 for first load).
// Success transfers exclusive ownership of a fresh payload to the store.
// On failure it remains with the caller. Never pass a borrowed payload.
// A snapshot pins lifetime. The resource API defines which parameters can
// change in place and how callers synchronize access to them.
TCBASE_API bool
tc_resource_store_publish(tc_resource_store* store, tc_handle handle, uint64_t expected_version, void* payload);
// Optional name update and non-owning backlink inside the candidate payload.
// Both are set before readers can observe the new version.
TCBASE_API bool tc_resource_store_publish_named(tc_resource_store* store,
                                                tc_handle h,
                                                uint64_t expected_version,
                                                void* payload,
                                                const char* name,
                                                const tc_resource_snapshot** backlink);
// With a non-null retained output the caller owns a read of this exact
// publication, even if a subsequent writer has already retired it on return.
TCBASE_API bool tc_resource_store_publish_and_read(tc_resource_store* store,
                                                   tc_handle h,
                                                   uint64_t expected_version,
                                                   void* payload,
                                                   const char* name,
                                                   const tc_resource_snapshot** backlink,
                                                   const tc_resource_snapshot** retained);
// Atomic publication across a set of records (possibly in different stores).
// A null payload is a validation-only entry. Other entries have the same
// ownership and output semantics as publish_and_read. Each target must be
// unique. On failure no payload is consumed, on success all are consumed.
// Storage for entries and output slots must remain valid until publication.
typedef struct tc_resource_publication {
    tc_resource_store* store;
    tc_handle handle;
    uint64_t expected_version;
    void* payload;
    const char* name;
    const tc_resource_snapshot** backlink;
    const tc_resource_snapshot** retained;
} tc_resource_publication;

TCBASE_API bool tc_resource_store_publish_batch(const tc_resource_publication* items, size_t count);

TCBASE_API bool tc_resource_snapshot_retain(const tc_resource_snapshot* snapshot);
// No loading or waiting for a provider. NULL if the handle is stale or no
// data has been published. Each successful read must be released once.
TCBASE_API const tc_resource_snapshot* tc_resource_store_read(tc_resource_store* store, tc_handle handle);
TCBASE_API uint64_t tc_resource_snapshot_version(const tc_resource_snapshot* snapshot);
TCBASE_API const void* tc_resource_snapshot_data(const tc_resource_snapshot* snapshot);
TCBASE_API void tc_resource_snapshot_release(const tc_resource_snapshot* snapshot);

#ifdef __cplusplus
}
#endif

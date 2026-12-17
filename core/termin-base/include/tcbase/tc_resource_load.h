// Process-wide coordination for typed stores. No job queue or thread affinity.
#pragma once

#include <tcbase/tc_resource_store.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum tc_resource_load_result {
    TC_LOAD_LOADED,
    TC_LOAD_PENDING,
    TC_LOAD_FAILED,
    TC_LOAD_REENTRANT,
    TC_LOAD_NO_PROVIDER,
    TC_LOAD_CANCELLED
} tc_resource_load_result;

typedef enum tc_resource_load_mode {
    TC_LOAD_ENSURE, // A resident version satisfies this request even during a reload.
    TC_LOAD_RELOAD
} tc_resource_load_mode;

typedef struct tc_resource_load_ticket tc_resource_load_ticket;
typedef struct tc_resource_load_job tc_resource_load_job;

// Borrowed for the duration of prepare. A synchronous dependency (even on
// another executor) passes this context as its parent. Independent roots pass NULL.
typedef struct tc_resource_load_context {
    tc_resource_store* store;
    tc_handle handle;
    const char* uuid; // canonical, including when the caller used an alias
    uint64_t expected_version;
    const struct tc_resource_load_context* parent;
    const tc_resource_load_ticket* ticket; // borrowed, poll for cancellation
    tc_resource_load_mode mode; // original leader's request, including after a suspension
} tc_resource_load_context;

// Return a fresh store-compatible payload or NULL on failure. Only the
// coordinator publishes it. discard handles an unaccepted candidate.
typedef struct tc_resource_load_provider {
    void* (*prepare)(const tc_resource_load_context* context, void* user);
    void (*discard)(void* payload, void* user);
    void (*release_user)(void* user); // optional, once after removal and the last call
    void* user;
    // Optional typed publication, invoked only after admission by the coordinator.
    // Success consumes the candidate. Failure leaves it for discard.
    bool (*commit)(const tc_resource_load_context* context, void* candidate, void* user);
    // Optional executor. On true, run or cancel exactly once, even at shutdown.
    // On false the coordinator cancels the job. Never prepare on the submitting frame.
    bool (*submit)(tc_resource_load_job* job, void* user);
} tc_resource_load_provider;

// A provider may suspend instead of blocking on a dependency. Call once during
// prepare/resume, then return NULL. On success the coordinator retains dependency
// and owns state. It calls resume once after a successful dependency (outside
// locks, possibly on its executor), or propagates failure/cancellation, then
// releases state exactly once. Resume receives a fresh context for the same
// request and expected version. It may suspend again. Cycles are rejected.
typedef void* (*tc_resource_load_resume_fn)(const tc_resource_load_context*, void* state);
TCBASE_API bool tc_resource_load_defer(const tc_resource_load_context* context,
                                       tc_resource_load_ticket* dependency,
                                       tc_resource_load_resume_fn resume,
                                       void (*release_state)(void*), void* state);

// Propagate cancellation of a synchronous dependency. Only valid inside
// prepare/resume. Return NULL afterwards, just as for a deferred dependency.
TCBASE_API void tc_resource_load_cancel_preparation(const tc_resource_load_context* context);

// One registration per typed store. A nonzero token transfers ownership
// of user to the coordinator. Old tokens cannot remove later registrations.
TCBASE_API uint64_t tc_resource_load_register(tc_resource_store* store, tc_resource_load_provider provider);
// Detach immediately and cancel preparations. A commit already admitted can
// finish. Keep callback code loaded until release_user has run.
TCBASE_API bool tc_resource_load_unregister(uint64_t token);

// The first caller runs prepare synchronously. A joiner or suspended leader gets PENDING and,
// if requested, one ticket reference. All other results set *pending to NULL.
// The operation retains the record through completion. The caller must own
// its own reference to use the record afterwards. Tickets retain only status.
TCBASE_API tc_resource_load_result tc_resource_load_request(tc_resource_store* store,
                                                            tc_handle handle,
                                                            tc_resource_load_mode mode,
                                                            const tc_resource_load_context* parent,
                                                            tc_resource_load_ticket** pending);
TCBASE_API tc_resource_load_result tc_resource_load_poll(const tc_resource_load_ticket* ticket);
// On success, invokes callback exactly once outside coordinator locks, inline
// if already terminal or on the completing/cancelling thread. The observer
// may release its ticket immediately. Keep user alive until callback and
// only signal work there: never wait for the executor or touch a scene.
typedef void (*tc_resource_load_completion_fn)(tc_resource_load_result result, void* user);
TCBASE_API bool tc_resource_load_on_complete(tc_resource_load_ticket* ticket,
                                            tc_resource_load_completion_fn callback, void* user);
// Independent cold root. Reserves the operation before submitting it once.
// The ticket contract is the same as request, including for the first caller.
TCBASE_API tc_resource_load_result tc_resource_load_enqueue(tc_resource_store* store,
                                                           tc_handle handle,
                                                           tc_resource_load_ticket** pending);
// Independent demand read. Report pending tickets to the calling thread's
// innermost ResourceLoadScope, if any. Explicit preloads use enqueue instead.
TCBASE_API tc_resource_load_result tc_resource_load_enqueue_observed(tc_resource_store* store, tc_handle handle);
TCBASE_API void tc_resource_load_run(tc_resource_load_job* job);
TCBASE_API void tc_resource_load_cancel(tc_resource_load_job* job);
// Only for independent consumers. Never block a provider or the frame on a dependency.
TCBASE_API tc_resource_load_result tc_resource_load_wait(const tc_resource_load_ticket* ticket);
TCBASE_API void tc_resource_load_release(tc_resource_load_ticket* ticket);

// Initially running. Stop detaches all providers and signals joiners without
// waiting for prepare. Join request executors before closing their stores.
// Restart is rejected while any detached provider is still in use.
TCBASE_API void tc_resource_load_stop(void);
TCBASE_API bool tc_resource_load_start(void);

#ifdef __cplusplus
}
#endif

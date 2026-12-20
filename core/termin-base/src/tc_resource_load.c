#include <tcbase/tc_log.h>
#include <tcbase/tc_resource_load.h>
#include "resource_store_internal.h"
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static SRWLOCK mutex = SRWLOCK_INIT;
static CONDITION_VARIABLE changed = CONDITION_VARIABLE_INIT;
static void lock(void) {
    AcquireSRWLockExclusive(&mutex);
}
static void unlock(void) {
    ReleaseSRWLockExclusive(&mutex);
}
static void wait_for_change(void) {
    SleepConditionVariableSRW(&changed, &mutex, INFINITE, 0);
}
static void notify_all(void) {
    WakeAllConditionVariable(&changed);
}
#else
#include <pthread.h>
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static void lock(void) {
    pthread_mutex_lock(&mutex);
}
static void unlock(void) {
    pthread_mutex_unlock(&mutex);
}
static void wait_for_change(void) {
    pthread_cond_wait(&changed, &mutex);
}
static void notify_all(void) {
    pthread_cond_broadcast(&changed);
}
#endif

typedef struct registration {
    struct registration* next;
    tc_resource_store* store;
    tc_resource_load_provider provider;
    uint64_t token;
    size_t refs; // registry plus leaders, never joiners
} registration;

typedef struct continuation {
    tc_resource_load_ticket* dependency;
    tc_resource_load_resume_fn resume;
    void (*release)(void*);
    void* state;
    tc_resource_load_mode mode;
    uint64_t expected;
    char uuid[TC_UUID_SIZE];
} continuation;

typedef struct completion {
    struct completion* next;
    tc_resource_load_completion_fn callback;
    void* user;
} completion;

struct tc_resource_load_ticket {
    struct tc_resource_load_ticket* next;
    registration* owner; // only while linked
    tc_handle handle;
    size_t refs; // one leader and zero or more independent observers
    tc_resource_load_result result;
    bool committing;
    continuation* after;
    bool suspended; // no provider call on the stack, safe to resume
    completion* observers;
};

struct tc_resource_load_job {
    tc_resource_load_ticket* leader;
    tc_resource_load_context context;
    char uuid[TC_UUID_SIZE];
};

// Only active calls are indexed. There is no coordinator state per idle asset.
static registration* providers;
static tc_resource_load_ticket* active;
static uint64_t next_token = 1;
static size_t live_providers;
static bool stopped;
static void drain_ready(bool allow_resume);

static registration* find_provider(tc_resource_store* store) {
    for (registration* p = providers; p; p = p->next) {
        if (p->store == store)
            return p;
    }
    return NULL;
}

uint64_t tc_resource_load_register(tc_resource_store* store, tc_resource_load_provider provider) {
    if (!store || !provider.prepare || !provider.discard) {
        tc_log_error("[resource_load] store, prepare and discard required");
        return 0;
    }
    registration* p = malloc(sizeof(*p));
    if (!p) {
        tc_log_error("[resource_load] provider allocation failed");
        return 0;
    }
    lock();
    if (stopped || !next_token || find_provider(store)) {
        unlock();
        free(p);
        tc_log_error("[resource_load] registration rejected (stopped, duplicate store or token exhausted)");
        return 0;
    }
    uint64_t token = next_token++;
    *p = (registration){providers, store, provider, token, 1};
    providers = p;
    ++live_providers;
    unlock();
    return token;
}

static void release_provider(registration* p) {
    lock();
    bool last = --p->refs == 0;
    unlock();
    if (last) {
        if (p->provider.release_user)
            p->provider.release_user(p->provider.user);
        free(p);
        lock();
        --live_providers;
        unlock();
    }
}

bool tc_resource_load_on_complete(tc_resource_load_ticket* ticket, tc_resource_load_completion_fn callback, void* user) {
    if (!ticket || !callback)
        return false;
    lock();
    tc_resource_load_result result = ticket->result;
    if (result == TC_LOAD_PENDING) {
        completion* item = malloc(sizeof(*item));
        if (!item) {
            unlock();
            tc_log_error("[resource_load] cannot allocate completion observer");
            return false;
        }
        *item = (completion){ticket->observers, callback, user};
        ticket->observers = item;
    }
    unlock();
    if (result != TC_LOAD_PENDING)
        callback(result, user);
    return true;
}

static void dispatch(completion* list, tc_resource_load_result result) {
    while (list) {
        completion* next = list->next;
        list->callback(result, list->user);
        free(list);
        list = next;
    }
}

static completion* cancel_locked(registration* owner) {
    completion* cancelled = NULL;
    for (tc_resource_load_ticket* t = active; t; t = t->next) {
        if ((!owner || t->owner == owner) && !t->committing && t->result == TC_LOAD_PENDING) {
            t->result = TC_LOAD_CANCELLED;
            while (t->observers) {
                completion* item = t->observers;
                t->observers = item->next;
                item->next = cancelled;
                cancelled = item;
            }
        }
    }
    notify_all();
    return cancelled;
}

bool tc_resource_load_unregister(uint64_t token) {
    lock();
    registration** link = &providers;
    while (*link && (*link)->token != token)
        link = &(*link)->next;
    registration* p = *link;
    completion* cancelled = NULL;
    if (p) {
        *link = p->next;
        cancelled = cancel_locked(p);
    }
    unlock();
    if (!p)
        return false;
    dispatch(cancelled, TC_LOAD_CANCELLED);
    drain_ready(false);
    release_provider(p);
    return true;
}

void tc_resource_load_stop(void) {
    lock();
    stopped = true;
    registration* detached = providers;
    providers = NULL;
    completion* cancelled = cancel_locked(NULL);
    unlock();
    dispatch(cancelled, TC_LOAD_CANCELLED);
    drain_ready(false);
    while (detached) {
        registration* next = detached->next;
        release_provider(detached);
        detached = next;
    }
}

bool tc_resource_load_start(void) {
    lock();
    bool ready = !stopped || !live_providers;
    if (ready)
        stopped = false;
    unlock();
    if (!ready)
        tc_log_error("[resource_load] previous provider calls have not finished");
    return ready;
}

tc_resource_load_result tc_resource_load_poll(const tc_resource_load_ticket* ticket) {
    if (!ticket)
        return TC_LOAD_FAILED;
    lock();
    tc_resource_load_result result = ticket->result;
    unlock();
    return result;
}

tc_resource_load_result tc_resource_load_wait(const tc_resource_load_ticket* ticket) {
    if (!ticket)
        return TC_LOAD_FAILED;
    lock();
    while (ticket->result == TC_LOAD_PENDING)
        wait_for_change();
    tc_resource_load_result result = ticket->result;
    unlock();
    return result;
}

void tc_resource_load_release(tc_resource_load_ticket* ticket) {
    if (!ticket)
        return;
    lock();
    bool last = --ticket->refs == 0;
    unlock();
    if (last)
        free(ticket);
}

// Under the coordinator lock, inspect the store only via its metadata copy.
// It runs no callbacks. Serializing this check with removal of completed
// calls prevents a late joiner from starting a second cold load.
static tc_resource_load_result select_request(tc_resource_load_context* context,
                                              tc_resource_load_mode mode,
                                              tc_resource_load_ticket** pending,
                                              tc_resource_record_info* info,
                                              tc_resource_load_ticket** leader) {
    if (stopped)
        return TC_LOAD_CANCELLED;
    if (!tc_resource_store_info(context->store, context->handle, info) || !info->published)
        return TC_LOAD_CANCELLED;
    if (mode == TC_LOAD_ENSURE && info->resident)
        return TC_LOAD_LOADED;
    for (const tc_resource_load_context* p = context->parent; p; p = p->parent) {
        if (p->store == context->store && tc_handle_eq(p->handle, context->handle))
            return TC_LOAD_REENTRANT;
    }
    for (tc_resource_load_ticket* t = active; t; t = t->next) {
        if (t->owner->store == context->store && tc_handle_eq(t->handle, context->handle) &&
            t->result == TC_LOAD_PENDING) {
            if (pending) {
                if (t->refs == SIZE_MAX)
                    return TC_LOAD_FAILED;
                ++t->refs;
                *pending = t;
            }
            return TC_LOAD_PENDING;
        }
    }
    registration* owner = find_provider(context->store);
    if (!owner)
        return TC_LOAD_NO_PROVIDER;
    tc_resource_load_ticket* t = calloc(1, sizeof(*t));
    if (!t)
        return TC_LOAD_FAILED;
    ++owner->refs;
    *t = (tc_resource_load_ticket){
        .next = active, .owner = owner, .handle = context->handle, .refs = 1, .result = TC_LOAD_PENDING};
    active = t;
    *leader = t;
    context->ticket = t;
    context->uuid = info->uuid;
    context->expected_version = info->version;
    return TC_LOAD_PENDING;
}

bool tc_resource_load_defer(const tc_resource_load_context* context, tc_resource_load_ticket* dependency,
                            tc_resource_load_resume_fn resume, void (*release_state)(void*), void* state) {
    if (!context || !context->ticket || !dependency || !resume || !release_state)
        return false;
    continuation* next = malloc(sizeof(*next));
    if (!next) {
        tc_log_error("[resource_load] continuation allocation failed");
        return false;
    }
    *next = (continuation){.dependency = dependency, .resume = resume, .release = release_state,
                           .state = state, .expected = context->expected_version, .mode = context->mode};
    strncpy(next->uuid, context->uuid, sizeof(next->uuid) - 1);
    lock();
    tc_resource_load_ticket* t = (tc_resource_load_ticket*)context->ticket;
    // The parent path catches recursion on one call stack. These edges also
    // catch independently started roots trying to suspend on one another.
    bool cycle = false;
    for (const tc_resource_load_ticket* p = dependency; p; p = p->after ? p->after->dependency : NULL) {
        if (p == t) {
            cycle = true;
            break;
        }
    }
    bool ok = !cycle && !t->after && !t->committing && t->result == TC_LOAD_PENDING &&
              dependency->refs < SIZE_MAX;
    if (ok) {
        ++dependency->refs;
        t->after = next;
    }
    unlock();
    if (!ok) {
        free(next);
        if (cycle)
            tc_log_error("[resource_load] deferred dependency cycle at '%s'", context->uuid);
    }
    return ok;
}

void tc_resource_load_cancel_preparation(const tc_resource_load_context* context) {
    if (!context || !context->ticket) {
        tc_log_error("[resource_load] cannot cancel preparation without an active ticket");
        return;
    }
    tc_resource_load_ticket* ticket = (tc_resource_load_ticket*)context->ticket;
    lock();
    if (ticket->result == TC_LOAD_PENDING && !ticket->committing) {
        ticket->result = TC_LOAD_CANCELLED;
        notify_all();
    }
    unlock();
    // run_provider owns cleanup and dispatches observers on return.
}

static void release_continuation(continuation* next) {
    if (!next)
        return;
    next->release(next->state);
    tc_resource_load_release(next->dependency);
    free(next);
}

static tc_resource_load_result run_provider(tc_resource_load_ticket* t, const tc_resource_load_context* context,
                                            continuation* resume) {
    const tc_resource_load_provider* provider = &t->owner->provider;
    void* candidate = NULL;
    if (tc_resource_load_poll(t) == TC_LOAD_PENDING) {
        candidate = resume ? resume->resume(context, resume->state) : provider->prepare(context, provider->user);
    }

    release_continuation(resume);

    // Until prepare has returned even a completed dependency cannot resume
    // this operation. The caller drains ready continuations after this handoff.
    lock();
    if (t->after && !candidate && t->result == TC_LOAD_PENDING) {
        // The current caller keeps its reference through polling or release.
        // Give the suspended call its own reference before another thread
        // can claim it in drain_ready().
        ++t->refs;
        t->suspended = true;
        unlock();
        return TC_LOAD_PENDING;
    }
    continuation* abandoned = t->after;
    t->after = NULL;
    bool commit = !abandoned && candidate && t->result == TC_LOAD_PENDING;
    t->committing = commit;
    unlock();
    release_continuation(abandoned);
    bool published = false;
    if (commit) {
        published = provider->commit
                        ? provider->commit(context, candidate, provider->user)
                        : tc_resource_store_publish(context->store, context->handle, context->expected_version, candidate);
    }
    lock();
    if (t->result == TC_LOAD_PENDING)
        t->result = published ? TC_LOAD_LOADED : TC_LOAD_FAILED;
    tc_resource_load_result result = t->result;
    tc_resource_load_ticket** link = &active;
    while (*link != t)
        link = &(*link)->next;
    *link = t->next;
    t->next = NULL;
    completion* observers = t->observers;
    t->observers = NULL;
    notify_all();
    unlock();

    dispatch(observers, result);
    if (candidate && !published)
        provider->discard(candidate, provider->user);
    return result;
}

static void advance(tc_resource_load_ticket* leader, const tc_resource_load_context* context, continuation* resume) {
    tc_resource_load_result result = run_provider(leader, context, resume);
    if (result == TC_LOAD_PENDING)
        return; // the suspended call retains its leader and registration
    if (result == TC_LOAD_FAILED)
        tc_log_error("[resource_load] load failed for '%s'", context->uuid);
    else if (result == TC_LOAD_CANCELLED)
        tc_log_debug("[resource_load] cancelled load for '%s'", context->uuid);
    tc_resource_store_end_request(context->store, context->handle);
    release_provider(leader->owner);
}

// No recursive chain of completion callbacks, no worker blocked waiting
// for work that may be queued behind itself. Claim one call at a time.
static void drain_ready(bool allow_resume) {
    for (;;) {
        lock();
        tc_resource_load_ticket* t = active;
        for (; t; t = t->next) {
            if (!t->suspended)
                continue;
            if (t->result != TC_LOAD_PENDING)
                break;
            tc_resource_load_result dependency = t->after->dependency->result;
            if (dependency != TC_LOAD_PENDING && (allow_resume || dependency != TC_LOAD_LOADED))
                break;
        }
        if (!t) {
            unlock();
            return;
        }
        continuation* next = t->after;
        t->after = NULL;
        t->suspended = false;
        tc_resource_load_result status = next->dependency->result;
        if (t->result == TC_LOAD_PENDING && status != TC_LOAD_LOADED)
            t->result = status;
        char uuid[TC_UUID_SIZE];
        memcpy(uuid, next->uuid, sizeof(uuid));
        tc_resource_load_context context = {.store = t->owner->store, .handle = t->handle,
            .uuid = uuid, .expected_version = next->expected, .ticket = t, .mode = next->mode};
        unlock();
        advance(t, &context, next);
        tc_resource_load_release(t);
    }
}

static tc_resource_load_result finish(tc_resource_load_ticket* leader, const tc_resource_load_context* context,
                                      tc_resource_load_ticket** pending) {
    lock();
    // Rejecting a frame submission or cancelling a job may propagate errors,
    // but must never pick up unrelated successful preparations on the caller.
    bool allow_resume = leader->result == TC_LOAD_PENDING;
    unlock();
    advance(leader, context, NULL);
    drain_ready(allow_resume);
    tc_resource_load_result result = tc_resource_load_poll(leader);
    if (result == TC_LOAD_PENDING && pending)
        *pending = leader;
    else
        tc_resource_load_release(leader);
    return result;
}

void tc_resource_load_run(tc_resource_load_job* job) {
    finish(job->leader, &job->context, NULL);
    free(job);
}

void tc_resource_load_cancel(tc_resource_load_job* job) {
    lock();
    job->leader->result = TC_LOAD_CANCELLED;
    unlock();
    tc_resource_load_run(job);
}

// The submit callback may hand the job to a worker that finishes before
// submit returns. Keep both its registration and the observer alive.
static tc_resource_load_result enqueue(tc_resource_load_ticket* leader, const tc_resource_load_context* context,
                                        tc_resource_load_ticket** pending) {
    registration* owner = leader->owner;
    tc_resource_load_job* job = owner->provider.submit ? malloc(sizeof(*job)) : NULL;
    if (!job) {
        tc_log_error("[resource_load] missing executor or job allocation failed for '%s'", context->uuid);
        lock();
        if (leader->result == TC_LOAD_PENDING)
            leader->result = TC_LOAD_FAILED;
        unlock();
        return finish(leader, context, pending);
    }
    job->leader = leader;
    job->context = *context;
    memcpy(job->uuid, context->uuid, sizeof(job->uuid));
    job->context.uuid = job->uuid;
    lock();
    ++owner->refs;
    ++leader->refs;
    unlock();
    if (!owner->provider.submit(job, owner->provider.user))
        tc_resource_load_cancel(job);
    release_provider(owner);
    tc_resource_load_result result = tc_resource_load_poll(leader);
    if (result == TC_LOAD_PENDING && pending)
        *pending = leader;
    else
        tc_resource_load_release(leader);
    return result;
}

static tc_resource_load_result request(tc_resource_store* store,
                                       tc_handle handle,
                                       tc_resource_load_mode mode,
                                       const tc_resource_load_context* parent,
                                       tc_resource_load_ticket** pending,
                                       bool deferred) {
    if (pending)
        *pending = NULL;
    if (!store || (mode != TC_LOAD_ENSURE && mode != TC_LOAD_RELOAD)) {
        tc_log_error("[resource_load] invalid store or load mode");
        return TC_LOAD_FAILED;
    }
    if (!tc_resource_store_begin_request(store, handle)) {
        tc_log_warn("[resource_load] expired declaration (%u,%u)", handle.index, handle.generation);
        return TC_LOAD_CANCELLED;
    }

    tc_resource_load_context context = {.store = store, .handle = handle, .parent = parent, .mode = mode};
    tc_resource_record_info info = {0};
    tc_resource_load_ticket* leader = NULL;
    lock();
    tc_resource_load_result result = select_request(&context, mode, pending, &info, &leader);
    unlock();
    if (leader)
        return deferred ? enqueue(leader, &context, pending) : finish(leader, &context, pending);

    if (result == TC_LOAD_REENTRANT)
        tc_log_error("[resource_load] dependency cycle: '%s' requested '%s' again", parent->uuid, info.uuid);
    else if (result == TC_LOAD_NO_PROVIDER)
        tc_log_warn("[resource_load] no provider for '%s'", info.uuid);
    else if (result == TC_LOAD_FAILED)
        tc_log_error("[resource_load] request allocation failed for '%s'", info.uuid);
    tc_resource_store_end_request(store, handle);
    return result;
}

tc_resource_load_result tc_resource_load_request(tc_resource_store* store,
                                                 tc_handle handle,
                                                 tc_resource_load_mode mode,
                                                 const tc_resource_load_context* parent,
                                                 tc_resource_load_ticket** pending) {
    return request(store, handle, mode, parent, pending, false);
}

tc_resource_load_result tc_resource_load_enqueue(tc_resource_store* store, tc_handle handle,
                                                 tc_resource_load_ticket** pending) {
    return request(store, handle, TC_LOAD_ENSURE, NULL, pending, true);
}

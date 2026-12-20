#include <termin/engine/scene_resources.hpp>

#include <condition_variable>
#include <cstdio>
#include <mutex>

namespace {
    const char* reason(tc_resource_load_result result) {
        switch (result) {
        case TC_LOAD_CANCELLED:
            return "cancelled or retired";
        case TC_LOAD_NO_PROVIDER:
            return "no provider";
        case TC_LOAD_REENTRANT:
            return "dependency cycle";
        default:
            return "load failed";
        }
    }

    struct PreloadState {
        termin::ResourceSet roots;
        std::mutex mutex;
        std::condition_variable changed;
        size_t remaining = 0;
        tc_resource_load_result status = TC_LOAD_PENDING;
        char error[TC_UUID_SIZE + 128]{};
        tc_resource_load_completion_fn callback = nullptr;
        void* user = nullptr;

        // A terminal result wins once. Neither logging nor waking a client
        // may run with our mutex (or the coordinator lock) held.
        bool complete(tc_resource_load_result result, const tc_graphics_resource* ref = nullptr) {
            tc_resource_load_completion_fn notify;
            void* context;
            char uuid[TC_UUID_SIZE]{};
            if (result != TC_LOAD_LOADED && ref)
                termin::resource_uuid(*ref, uuid);
            {
                std::lock_guard lock(mutex);
                if (status != TC_LOAD_PENDING)
                    return false;
                if (result == TC_LOAD_LOADED && --remaining != 0)
                    return false;
                if (result != TC_LOAD_LOADED && ref) {
                    const auto* adapter = termin::graphics_resource_adapter(ref->kind);
                    std::snprintf(error,
                                  sizeof(error),
                                  "%s '%s' (%u,%u): %s",
                                  adapter->field.data(),
                                  uuid,
                                  ref->handle.index,
                                  ref->handle.generation,
                                  reason(result));
                }
                status = result;
                notify = callback;
                context = user;
            }
            changed.notify_all();
            if (error[0])
                tc_log(TC_LOG_ERROR, "[resources] Preload %s", error);
            if (notify)
                notify(result, context);
            return true;
        }
    };

    // An abandoned caller must not pin its whole set until another consumer
    // finishes using a shared job. The coordinator owns that job independently.
    struct Observer {
        std::weak_ptr<PreloadState> state;
        tc_graphics_resource ref;

        static void done(tc_resource_load_result result, void* user) {
            std::unique_ptr<Observer> observer(static_cast<Observer*>(user));
            if (auto state = observer->state.lock())
                state->complete(result, &observer->ref);
        }
    };
} // namespace

struct tc_resource_preload {
    std::shared_ptr<PreloadState> state = std::make_shared<PreloadState>();
};

const termin::ResourceSet& termin::ResourcePreload::roots() const& {
    return op_->state->roots;
}

tc_resource_preload* tc_preload_resources(const tc_resource_set* set) {
    if (!set) {
        tc_log(TC_LOG_ERROR, "[resources] Missing preload set");
        return nullptr;
    }
    try {
        auto op = std::make_unique<tc_resource_preload>();
        auto& state = *op->state;
        const size_t count = tc_resource_set_size(set);
        for (size_t i = 0; i < count; ++i) {
            tc_graphics_resource ref{};
            if (!tc_resource_set_at(set, i, &ref) || !tc_resource_set_add(state.roots.get(), ref)) {
                tc_log(TC_LOG_ERROR, "[resources] Cannot retain preload root %zu", i);
                return nullptr;
            }
        }
        // Count before submitting: a worker can finish even before enqueue returns.
        state.remaining = count;
        if (!count)
            state.status = TC_LOAD_LOADED;
        for (size_t i = 0; i < count && tc_resource_preload_status(op.get()) == TC_LOAD_PENDING; ++i) {
            auto ref = state.roots.at(i);
            tc_resource_load_ticket* ticket = nullptr;
            auto result = termin::enqueue_resource(ref, &ticket);
            if (result != TC_LOAD_PENDING) {
                state.complete(result, &ref);
                continue;
            }
            auto* observer = new (std::nothrow) Observer{op->state, ref};
            if (!observer || !tc_resource_load_on_complete(ticket, Observer::done, observer)) {
                delete observer;
                state.complete(TC_LOAD_FAILED, &ref);
            }
            tc_resource_load_release(ticket);
        }
        return op.release();
    } catch (const std::exception& e) {
        tc_log(TC_LOG_ERROR, "[resources] Cannot start preload: %s", e.what());
        return nullptr;
    }
}

tc_resource_load_result tc_resource_preload_status(const tc_resource_preload* op) {
    if (!op)
        return TC_LOAD_FAILED;
    std::lock_guard lock(op->state->mutex);
    return op->state->status;
}

const char* tc_resource_preload_error(const tc_resource_preload* op) {
    if (!op)
        return "Missing preload operation";
    std::lock_guard lock(op->state->mutex);
    return op->state->status == TC_LOAD_PENDING ? "" : op->state->error;
}

tc_resource_load_result tc_resource_preload_wait(const tc_resource_preload* op) {
    if (!op)
        return TC_LOAD_FAILED;
    auto state = op->state;
    std::unique_lock lock(state->mutex);
    state->changed.wait(lock, [&] { return state->status != TC_LOAD_PENDING; });
    return state->status;
}

bool tc_resource_preload_on_complete(tc_resource_preload* op, tc_resource_load_completion_fn callback, void* user) {
    if (!op || !callback)
        return false;
    auto state = op->state;
    tc_resource_load_result result;
    {
        std::lock_guard lock(state->mutex);
        if (state->callback)
            return false;
        state->callback = callback;
        state->user = user;
        result = state->status;
    }
    if (result != TC_LOAD_PENDING)
        callback(result, user);
    return true;
}

bool tc_resource_preload_cancel(tc_resource_preload* op) {
    if (!op)
        return false;
    auto state = op->state;
    return state->complete(TC_LOAD_CANCELLED);
}

void tc_resource_preload_free(tc_resource_preload* op) {
    tc_resource_preload_cancel(op);
    delete op;
}

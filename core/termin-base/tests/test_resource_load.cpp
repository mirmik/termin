#include <tcbase/tc_resource_load.h>

#include <atomic>
#include <barrier>
#include <cstring>
#include <thread>
#include <utility>

#include "guard_main.h"

namespace {
    void dispose(void* data) {
        delete static_cast<int*>(data);
    }

    struct Store {
        tc_pool_generation_epoch epoch{};
        tc_resource_store* ptr = tc_resource_store_create(&epoch, dispose);
        tc_handle ship = tc_resource_store_declare(ptr, "ship");

        ~Store() {
            tc_resource_store_release(ptr, ship);
            CHECK(tc_resource_store_destroy(ptr));
        }

        tc_resource_load_result request(tc_resource_load_ticket** pending = nullptr,
                                        tc_resource_load_mode mode = TC_LOAD_ENSURE,
                                        const tc_resource_load_context* parent = nullptr) const {
            return tc_resource_load_request(ptr, ship, mode, parent, pending);
        }

        int value() const {
            const auto* snapshot = tc_resource_store_read(ptr, ship);
            const auto* data = static_cast<const int*>(tc_resource_snapshot_data(snapshot));
            int result = data ? *data : 0;
            tc_resource_snapshot_release(snapshot);
            return result;
        }
    };

    struct Probe {
        std::barrier<> gate{2};
        std::atomic<int> calls{0}, discarded{0}, released{0};
        std::atomic<bool> cancelled{false};
        bool pause = false;
        int value = 42;
        uint64_t expected = 0;
        bool canonical = false;

        static void* prepare(const tc_resource_load_context* context, void* user) {
            auto& p = *static_cast<Probe*>(user);
            ++p.calls;
            const int value = p.value;
            p.expected = context->expected_version;
            p.canonical = std::strcmp(context->uuid, "ship") == 0;
            if (p.pause) {
                p.gate.arrive_and_wait();
                p.gate.arrive_and_wait();
            }
            p.cancelled = tc_resource_load_poll(context->ticket) == TC_LOAD_CANCELLED;
            // Deliberately return a candidate even on cancellation.
            return value ? new int(value) : nullptr;
        }

        static void discard(void* data, void* user) {
            ++static_cast<Probe*>(user)->discarded;
            dispose(data);
        }

        static void release(void* user) {
            ++static_cast<Probe*>(user)->released;
            // Reenter the coordinator from a finalizer.
            tc_resource_load_unregister(0);
        }

        uint64_t install(Store& store) {
            return tc_resource_load_register(store.ptr, {prepare, discard, release, this});
        }
    };
} // namespace

TEST_CASE("a queued request protects a pinned record and leaves the registry pin intact") {
    tc_pool_generation_epoch epoch{};
    auto* store = tc_resource_store_create(&epoch, dispose);
    REQUIRE(store);
    auto ship = tc_resource_store_declare(store, "ship");
    REQUIRE(tc_resource_store_pin(store, ship));
    struct Queue {
        tc_resource_load_job* job = nullptr;
    } queue;
    tc_resource_load_provider provider{};
    provider.prepare = [](const tc_resource_load_context*, void*) -> void* { return new int(42); };
    provider.discard = [](void* data, void*) { dispose(data); };
    provider.user = &queue;
    provider.submit = [](tc_resource_load_job* job, void* user) {
        static_cast<Queue*>(user)->job = job;
        return true;
    };
    auto token = tc_resource_load_register(store, provider);
    REQUIRE(token);
    REQUIRE(tc_resource_load_enqueue(store, ship, nullptr) == TC_LOAD_PENDING);
    REQUIRE(queue.job);
    CHECK(tc_resource_store_release(store, ship));
    CHECK_FALSE(tc_resource_store_destroy_pinned(store, ship));
    tc_resource_load_run(queue.job);
    CHECK(tc_resource_load_unregister(token));
    const auto* snapshot = tc_resource_store_read(store, ship);
    REQUIRE(snapshot);
    CHECK(tc_resource_snapshot_version(snapshot) == 1);
    tc_resource_snapshot_release(snapshot);
    CHECK(tc_resource_store_destroy_pinned(store, ship));
    CHECK(tc_resource_store_destroy(store));
}

TEST_CASE("rejected jobs can retry and an executor may finish before submit returns") {
    Store store;
    Probe p;
    tc_resource_load_provider provider{Probe::prepare, Probe::discard, Probe::release, &p};
    provider.submit = [](tc_resource_load_job*, void*) { return false; };
    auto token = tc_resource_load_register(store.ptr, provider);
    REQUIRE(token);
    tc_resource_load_ticket* ticket = nullptr;
    CHECK(tc_resource_load_enqueue(store.ptr, store.ship, &ticket) == TC_LOAD_CANCELLED);
    CHECK(!ticket && p.calls == 0 && store.value() == 0);
    CHECK(tc_resource_load_unregister(token));
    CHECK(p.released == 1);

    provider.submit = [](tc_resource_load_job* job, void* user) {
        std::thread worker(tc_resource_load_run, job);
        worker.join();
        tc_resource_load_stop();
        CHECK(static_cast<Probe*>(user)->released == 1);
        return true;
    };
    REQUIRE(tc_resource_load_register(store.ptr, provider));
    CHECK(tc_resource_load_enqueue(store.ptr, store.ship, &ticket) == TC_LOAD_LOADED);
    CHECK(!ticket && p.calls == 1 && p.canonical && store.value() == 42);
    CHECK(p.released == 2);
    CHECK(tc_resource_load_start());
}

TEST_CASE("simultaneous cold requests have one leader and share the terminal result") {
    Store store;
    Probe p;
    p.pause = true;
    auto token = p.install(store);
    REQUIRE(token);
    std::barrier start(3);
    std::barrier joined(2);
    tc_resource_load_result results[2]{};
    auto request = [&](int i) {
        start.arrive_and_wait();
        tc_resource_load_ticket* ticket = nullptr;
        results[i] = store.request(&ticket);
        if (results[i] == TC_LOAD_PENDING) {
            joined.arrive_and_wait();
            results[i] = tc_resource_load_wait(ticket);
            tc_resource_load_release(ticket);
        }
    };
    std::thread a(request, 0), b(request, 1);
    start.arrive_and_wait();
    p.gate.arrive_and_wait();
    joined.arrive_and_wait();
    CHECK(p.calls == 1);
    p.gate.arrive_and_wait();
    a.join();
    b.join();
    CHECK(results[0] == TC_LOAD_LOADED);
    CHECK(results[1] == TC_LOAD_LOADED);
    CHECK(store.value() == 42);
    CHECK(tc_resource_load_unregister(token));
}

TEST_CASE("a cold load is shared through aliases, then retry and reload retain the previous version") {
    Store store;
    Probe p;
    CHECK(store.request() == TC_LOAD_NO_PROVIDER);
    REQUIRE(tc_resource_store_alias(store.ptr, store.ship, "legacy"));
    const auto token = p.install(store);
    REQUIRE(token);
    CHECK(!p.install(store));
    p.value = 0;
    p.pause = true;
    tc_resource_load_result first{};
    std::thread leader([&] {
        first = tc_resource_load_request(
            store.ptr, tc_resource_store_find(store.ptr, "legacy"), TC_LOAD_ENSURE, nullptr, nullptr);
    });
    p.gate.arrive_and_wait();
    tc_resource_load_ticket* ticket = nullptr;
    CHECK(store.request(&ticket) == TC_LOAD_PENDING);
    CHECK(tc_resource_load_poll(ticket) == TC_LOAD_PENDING);
    CHECK(p.canonical);
    CHECK(p.calls == 1);
    p.gate.arrive_and_wait();
    leader.join();
    CHECK(first == TC_LOAD_FAILED);
    CHECK(tc_resource_load_wait(ticket) == first);
    CHECK(store.value() == 0);

    p.pause = false;
    p.value = 1;
    CHECK(store.request() == TC_LOAD_LOADED);
    CHECK(store.request() == TC_LOAD_LOADED);
    CHECK(p.calls == 2);
    CHECK(tc_resource_load_poll(ticket) == TC_LOAD_FAILED);
    tc_resource_load_release(ticket);
    const auto* old = tc_resource_store_read(store.ptr, store.ship);
    REQUIRE(old);
    p.value = 2;
    p.pause = true;
    std::thread reload([&] { first = store.request(nullptr, TC_LOAD_RELOAD); });
    p.gate.arrive_and_wait();
    CHECK(store.request(&ticket) == TC_LOAD_LOADED);
    CHECK(!ticket);
    CHECK(store.value() == 1);
    CHECK(p.expected == 1);
    CHECK(store.request(&ticket, TC_LOAD_RELOAD) == TC_LOAD_PENDING);
    tc_resource_load_ticket* abandoned = nullptr;
    CHECK(store.request(&abandoned, TC_LOAD_RELOAD) == TC_LOAD_PENDING);
    tc_resource_load_release(abandoned);
    p.gate.arrive_and_wait();
    CHECK(tc_resource_load_wait(ticket) == TC_LOAD_LOADED);
    reload.join();
    CHECK(first == TC_LOAD_LOADED);
    CHECK(p.calls == 3);
    CHECK(*static_cast<const int*>(tc_resource_snapshot_data(old)) == 1);
    CHECK(store.value() == 2);
    tc_resource_snapshot_release(old);
    CHECK(tc_resource_load_unregister(token));
    CHECK(p.released == 1);
    CHECK(tc_resource_load_poll(ticket) == first);
    tc_resource_load_release(ticket);
    CHECK(store.request() == TC_LOAD_LOADED);
}

TEST_CASE("the explicit dependency chain crosses executors, independent roots on the same thread join") {
    Store a, b;
    REQUIRE(tc_handle_eq(a.ship, b.ship));
    struct Cycle {
        Store& a;
        Store& b;
        tc_resource_load_result independent{}, nested{}, cycle{};
        tc_resource_load_ticket* joined = nullptr;
    } state{a, b};
    auto prepare = +[](const tc_resource_load_context* context, void* user) -> void* {
        auto& s = *static_cast<Cycle*>(user);
        if (context->store == s.a.ptr) {
            s.independent = s.a.request(&s.joined);
            std::thread dependency([&] { s.nested = s.b.request(nullptr, TC_LOAD_ENSURE, context); });
            dependency.join();
        } else {
            s.cycle = s.a.request(nullptr, TC_LOAD_ENSURE, context);
        }
        return nullptr;
    };
    tc_resource_load_provider provider{prepare, [](void* data, void*) { dispose(data); }, nullptr, &state};
    auto ta = tc_resource_load_register(a.ptr, provider);
    auto tb = tc_resource_load_register(b.ptr, provider);
    REQUIRE(ta && tb);
    CHECK(a.request() == TC_LOAD_FAILED);
    CHECK(state.independent == TC_LOAD_PENDING);
    CHECK(state.nested == TC_LOAD_FAILED);
    CHECK(state.cycle == TC_LOAD_REENTRANT);
    CHECK(tc_resource_load_wait(state.joined) == TC_LOAD_FAILED);
    tc_resource_load_release(state.joined);
    CHECK(tc_resource_load_unregister(ta));
    CHECK(tc_resource_load_unregister(tb));
}

TEST_CASE("unpublish, redeclare and competing publication cannot redirect a prepared result") {
    Store store;
    Probe p;
    const auto token = p.install(store);
    REQUIRE(token);
    p.pause = true;
    auto old = store.ship;
    tc_resource_load_result first{};
    std::thread worker([&] { first = tc_resource_load_request(store.ptr, old, TC_LOAD_ENSURE, nullptr, nullptr); });
    p.gate.arrive_and_wait();
    CHECK(tc_resource_store_unpublish(store.ptr, old));
    CHECK(tc_resource_store_release(store.ptr, old));
    tc_resource_record_info info{};
    CHECK(tc_resource_store_info(store.ptr, old, &info));
    CHECK(info.owners == 1);
    store.ship = tc_resource_store_declare(store.ptr, "ship");
    CHECK(!tc_handle_eq(old, store.ship));
    p.pause = false;
    p.value = 7;
    CHECK(store.request() == TC_LOAD_LOADED);
    p.gate.arrive_and_wait();
    worker.join();
    CHECK(first == TC_LOAD_FAILED);
    CHECK(p.calls == 2);
    CHECK(p.discarded == 1);
    CHECK(store.value() == 7);
    auto reused = tc_resource_store_declare(store.ptr, "other");
    CHECK(reused.index == old.index);
    CHECK(reused.generation != old.generation);
    CHECK(tc_resource_load_request(store.ptr, old, TC_LOAD_ENSURE, nullptr, nullptr) == TC_LOAD_CANCELLED);
    CHECK(tc_resource_store_release(store.ptr, reused));

    p.pause = true;
    std::thread reload([&] { first = store.request(nullptr, TC_LOAD_RELOAD); });
    p.gate.arrive_and_wait();
    CHECK(tc_resource_store_publish(store.ptr, store.ship, 1, new int(9)));
    p.gate.arrive_and_wait();
    reload.join();
    CHECK(first == TC_LOAD_FAILED);
    CHECK(store.value() == 9);
    CHECK(p.discarded == 2);
    CHECK(tc_resource_load_unregister(token));
}

TEST_CASE("provider removal wakes observers before prepare returns and protects the replacement") {
    Store store;
    Probe old, replacement;
    old.pause = true;
    auto token = old.install(store);
    REQUIRE(token);
    tc_resource_load_result first{};
    std::thread worker([&] { first = store.request(); });
    old.gate.arrive_and_wait();
    tc_resource_load_ticket* ticket = nullptr;
    CHECK(store.request(&ticket) == TC_LOAD_PENDING);
    CHECK(tc_resource_load_unregister(token));
    CHECK(tc_resource_load_wait(ticket) == TC_LOAD_CANCELLED);
    CHECK(old.released == 0);
    CHECK(store.request() == TC_LOAD_NO_PROVIDER);
    auto next = replacement.install(store);
    CHECK(next && next != token);
    CHECK(!tc_resource_load_unregister(token));
    replacement.value = 17;
    CHECK(store.request() == TC_LOAD_LOADED);
    old.gate.arrive_and_wait();
    worker.join();
    CHECK(first == TC_LOAD_CANCELLED);
    CHECK(old.cancelled);
    CHECK(old.discarded == 1);
    CHECK(old.released == 1);
    CHECK(store.value() == 17);
    tc_resource_load_release(ticket);
    CHECK(tc_resource_load_unregister(next));
}

TEST_CASE("a previous version's disposer can remove the provider during an admitted commit") {
    struct State {
        uint64_t token = 0;
        bool removed = false;
        bool released = false;
        bool released_early = false;
    } state;
    struct Payload {
        State* owner;
    };
    auto drop = +[](void* data) {
        auto* payload = static_cast<Payload*>(data);
        if (auto* s = payload->owner) {
            s->removed = tc_resource_load_unregister(s->token);
            s->released_early = s->released;
        }
        delete payload;
    };
    tc_pool_generation_epoch epoch{};
    auto* store = tc_resource_store_create(&epoch, drop);
    auto h = tc_resource_store_declare(store, "reload");
    REQUIRE(tc_resource_store_publish(store, h, 0, new Payload{&state}));
    state.token =
        tc_resource_load_register(store,
                                  {[](const tc_resource_load_context*, void*) -> void* { return new Payload{}; },
                                   [](void* data, void*) { delete static_cast<Payload*>(data); },
                                   [](void* user) { static_cast<State*>(user)->released = true; },
                                   &state});
    REQUIRE(state.token);
    CHECK(tc_resource_load_request(store, h, TC_LOAD_RELOAD, nullptr, nullptr) == TC_LOAD_LOADED);
    CHECK(state.removed);
    CHECK(!state.released_early);
    CHECK(state.released);
    CHECK(tc_resource_store_release(store, h));
    CHECK(tc_resource_store_destroy(store));
}

TEST_CASE("stop cancels waiters without a frame, drains providers and allows a new lifetime") {
    Store a, b;
    Probe p, idle;
    p.pause = true;
    REQUIRE(p.install(a));
    REQUIRE(idle.install(b));
    tc_resource_load_result first{}, joined{};
    std::thread worker([&] { first = a.request(); });
    p.gate.arrive_and_wait();
    tc_resource_load_ticket* ticket = nullptr;
    CHECK(a.request(&ticket) == TC_LOAD_PENDING);
    std::thread observer([&] { joined = tc_resource_load_wait(ticket); });
    tc_resource_load_stop();
    observer.join();
    CHECK(joined == TC_LOAD_CANCELLED);
    CHECK(idle.released == 1);
    CHECK(p.released == 0);
    CHECK(b.request() == TC_LOAD_CANCELLED);
    CHECK(!tc_resource_load_start());
    p.gate.arrive_and_wait();
    worker.join();
    CHECK(first == TC_LOAD_CANCELLED);
    CHECK(p.cancelled);
    CHECK(p.released == 1);
    CHECK(p.discarded == 1);
    CHECK(a.value() == 0);
    CHECK(tc_resource_load_start());
    CHECK(a.request() == TC_LOAD_NO_PROVIDER);
    CHECK(tc_resource_load_poll(ticket) == TC_LOAD_CANCELLED);
    tc_resource_load_release(ticket);
}

namespace {
    // One manually dispatched queue entry per store. The tests choose the
    // execution order, including completion while prepare is still on stack.
    struct Deferred : Store {
        tc_resource_load_job* job = nullptr;
        tc_resource_load_ticket* ticket = nullptr;
        Deferred* first = nullptr;
        Deferred* second = nullptr;
        int prepares = 0, resumes = 0, releases = 0, discarded = 0;
        bool fail = false, finish_inside = false, rejected = false;
        uint64_t expected = 0;
        tc_resource_load_mode mode = TC_LOAD_ENSURE;
        uint64_t token = tc_resource_load_register(ptr, {prepare, discard, nullptr, this, nullptr, submit});

        ~Deferred() {
            if (job)
                tc_resource_load_cancel(job);
            tc_resource_load_unregister(token);
            tc_resource_load_release(ticket);
        }

        static bool submit(tc_resource_load_job* job, void* user) {
            auto& p = *static_cast<Deferred*>(user);
            if (p.job)
                return false;
            p.job = job;
            return true;
        }
        void enqueue() {
            REQUIRE(tc_resource_load_enqueue(ptr, ship, &ticket) == TC_LOAD_PENDING);
            REQUIRE(job && ticket);
        }
        void run() {
            tc_resource_load_run(std::exchange(job, nullptr));
        }
        static void discard(void* data, void* user) {
            ++static_cast<Deferred*>(user)->discarded;
            dispose(data);
        }
        static void release(void* state) {
            ++static_cast<Deferred*>(state)->releases;
            tc_resource_load_unregister(0); // cleanup may reenter the coordinator
        }
        void* suspend(const tc_resource_load_context* context, Deferred& dependency) {
            rejected = !tc_resource_load_defer(context, dependency.ticket, resume, release, this);
            if (!rejected && finish_inside) {
                const int before = resumes, released = releases;
                std::thread worker([&] { dependency.run(); });
                worker.join();
                CHECK(resumes == before);
                CHECK(releases == released);
            }
            return nullptr;
        }
        static void* prepare(const tc_resource_load_context* context, void* user) {
            auto& p = *static_cast<Deferred*>(user);
            ++p.prepares;
            p.mode = context->mode;
            if (p.first)
                return p.suspend(context, *p.first);
            return p.fail ? nullptr : new int(21);
        }
        static void* resume(const tc_resource_load_context* context, void* state) {
            auto& p = *static_cast<Deferred*>(state);
            ++p.resumes;
            p.expected = context->expected_version;
            CHECK(context->mode == p.mode);
            CHECK(context->store == p.ptr && tc_handle_eq(context->handle, p.ship));
            CHECK(std::strcmp(context->uuid, "ship") == 0);
            if (p.resumes == 1 && p.second)
                return p.suspend(context, *p.second);
            return new int(p.first->value() * 2);
        }
    };
} // namespace

TEST_CASE("completion observers survive early ticket release, shutdown and late registration") {
    struct Wake {
        int calls = 0;
        tc_resource_load_result result = TC_LOAD_PENDING;
        static void signal(tc_resource_load_result status, void* data) {
            tc_resource_load_unregister(0); // must run outside the coordinator lock
            auto& wake = *static_cast<Wake*>(data);
            ++wake.calls;
            wake.result = status;
        }
    };
    for (bool stop : {false, true}) {
        Wake first, second, late;
        Deferred task;
        task.enqueue();
        tc_resource_load_ticket* joined = nullptr;
        REQUIRE(task.request(&joined) == TC_LOAD_PENDING);
        REQUIRE(tc_resource_load_on_complete(joined, Wake::signal, &first));
        tc_resource_load_release(joined);
        REQUIRE(tc_resource_load_on_complete(task.ticket, Wake::signal, &second));
        CHECK(!first.calls && !second.calls);
        if (stop) {
            tc_resource_load_stop();
            CHECK(first.calls == 1 && second.calls == 1);
        }
        task.run();
        REQUIRE(tc_resource_load_on_complete(task.ticket, Wake::signal, &late));
        for (auto* wake : {&first, &second, &late}) {
            CHECK(wake->calls == 1);
            CHECK(wake->result == (stop ? TC_LOAD_CANCELLED : TC_LOAD_LOADED));
        }
        if (stop) REQUIRE(tc_resource_load_start());
    }
}

TEST_CASE("a suspended job frees its executor for a queued dependency and shares one publication") {
    Deferred parent, child;
    parent.first = &child;
    parent.enqueue();
    child.enqueue();
    parent.run();
    REQUIRE(tc_resource_load_poll(parent.ticket) == TC_LOAD_PENDING);
    CHECK(parent.value() == 0 && child.prepares == 0);
    tc_resource_load_ticket* joined = nullptr;
    REQUIRE(parent.request(&joined) == TC_LOAD_PENDING);
    CHECK(joined == parent.ticket);
    tc_resource_load_release(std::exchange(child.ticket, nullptr));
    child.run();
    CHECK(tc_resource_load_poll(parent.ticket) == TC_LOAD_LOADED);
    CHECK(tc_resource_load_poll(joined) == TC_LOAD_LOADED);
    tc_resource_load_release(joined);
    CHECK(parent.prepares == 1 && child.prepares == 1);
    CHECK(parent.resumes == 1 && parent.releases == 1);
    CHECK(parent.value() == 42 && parent.expected == 0);
    tc_resource_record_info info{};
    REQUIRE(tc_resource_store_info(parent.ptr, parent.ship, &info));
    CHECK(info.version == 1 && info.owners == 1);
}

TEST_CASE("a suspended request without an observer survives a second suspension") {
    Deferred parent, first, second;
    parent.first = &first;
    parent.second = &second;
    first.enqueue();
    second.enqueue();
    REQUIRE(parent.request() == TC_LOAD_PENDING);
    first.run();
    CHECK(parent.resumes == 1 && parent.releases == 1);
    CHECK(parent.value() == 0);
    second.run();
    CHECK(parent.resumes == 2 && parent.releases == 2);
    CHECK(parent.value() == 42);
}

TEST_CASE("registration racing the last publication cannot miss or duplicate a wake") {
    for (int i = 0; i < 32; ++i) {
        std::atomic<int> signals{0};
        Deferred task;
        task.enqueue();
        std::barrier start(2);
        std::thread worker([&] {
            start.arrive_and_wait();
            task.run();
        });
        start.arrive_and_wait();
        const bool registered = tc_resource_load_on_complete(task.ticket, [](tc_resource_load_result result, void* data) {
            if (result == TC_LOAD_LOADED)
                ++*static_cast<std::atomic<int>*>(data);
        }, &signals);
        tc_resource_load_release(std::exchange(task.ticket, nullptr));
        worker.join();
        CHECK(registered);
        CHECK(signals == 1);
    }
}

TEST_CASE("deferred failure, cancellation and competing publication release state exactly once") {
    enum Outcome { failure, cancel, stop, stale };
    for (auto outcome : {failure, cancel, stop, stale}) {
        Deferred parent, child;
        parent.first = &child;
        child.enqueue();
        REQUIRE(parent.request(&parent.ticket) == TC_LOAD_PENDING);
        REQUIRE(parent.ticket);
        if (outcome == stop) {
            tc_resource_load_stop();
            CHECK(parent.releases == 1 && parent.resumes == 0);
            CHECK(tc_resource_load_poll(parent.ticket) == TC_LOAD_CANCELLED);
            CHECK(!tc_resource_load_start());
            child.run();
            CHECK(tc_resource_load_start());
        } else if (outcome == cancel) {
            tc_resource_load_cancel(std::exchange(child.job, nullptr));
        } else {
            child.fail = outcome == failure;
            if (outcome == stale)
                REQUIRE(tc_resource_store_publish(parent.ptr, parent.ship, 0, new int(9)));
            child.run();
        }
        const auto result = outcome == stop || outcome == cancel ? TC_LOAD_CANCELLED : TC_LOAD_FAILED;
        CHECK(tc_resource_load_poll(parent.ticket) == result);
        CHECK(parent.releases == 1 && parent.resumes == (outcome == stale ? 1 : 0));
        CHECK(parent.discarded == parent.resumes && parent.expected == 0);
        CHECK(parent.value() == (outcome == stale ? 9 : 0));
    }
}

TEST_CASE("two independent tickets cannot suspend on each other") {
    Deferred a, b;
    a.first = &b;
    b.first = &a;
    a.enqueue();
    b.enqueue();
    a.run();
    REQUIRE(tc_resource_load_poll(a.ticket) == TC_LOAD_PENDING);
    b.run();
    CHECK(!a.rejected && b.rejected);
    CHECK(tc_resource_load_poll(a.ticket) == TC_LOAD_FAILED);
    CHECK(tc_resource_load_poll(b.ticket) == TC_LOAD_FAILED);
    CHECK(a.resumes == 0 && b.resumes == 0);
    CHECK(a.releases == 1 && b.releases == 0); // rejected defer never took ownership
}

TEST_CASE("dependencies finishing inside prepare and resume preserve the original request mode and version") {
    Deferred parent, first, second;
    REQUIRE(tc_resource_store_publish(parent.ptr, parent.ship, 0, new int(7)));
    parent.first = &first;
    parent.second = &second;
    parent.finish_inside = true;
    first.enqueue();
    second.enqueue();
    CHECK(parent.request(&parent.ticket, TC_LOAD_RELOAD) == TC_LOAD_LOADED);
    CHECK(!parent.ticket && parent.prepares == 1);
    CHECK(parent.resumes == 2 && parent.releases == 2);
    CHECK(parent.mode == TC_LOAD_RELOAD && first.mode == TC_LOAD_ENSURE && second.mode == TC_LOAD_ENSURE);
    CHECK(parent.expected == 1 && parent.value() == 42);
}

GUARD_TEST_MAIN();

TEST_CASE("a failed frame submission cannot run an unrelated ready continuation") {
    Deferred parent, child;
    Store frame;
    Probe no_executor;
    auto token = no_executor.install(frame);
    REQUIRE(token);
    REQUIRE(tc_resource_load_unregister(child.token));
    struct Dispatch {
        Deferred& child;
        Deferred& parent;
        Store& frame;
        int resumes = -1;
    } state{child, parent, frame};

    // Detach inside an admitted commit. The provider finalizer runs after
    // the child becomes ready and before its executor drains continuations.
    tc_resource_load_provider provider{};
    provider.user = &state;
    provider.prepare = [](const tc_resource_load_context*, void*) -> void* { return new int(21); };
    provider.discard = [](void* data, void*) { dispose(data); };
    provider.submit = [](tc_resource_load_job* job, void* user) {
        return Deferred::submit(job, &static_cast<Dispatch*>(user)->child);
    };
    provider.commit = [](const tc_resource_load_context* context, void* data, void* user) {
        auto& child = static_cast<Dispatch*>(user)->child;
        CHECK(tc_resource_load_unregister(child.token));
        return tc_resource_store_publish(child.ptr, child.ship, context->expected_version, data);
    };
    provider.release_user = [](void* user) {
        auto& state = *static_cast<Dispatch*>(user);
        CHECK(tc_resource_load_enqueue(state.frame.ptr, state.frame.ship, nullptr) == TC_LOAD_FAILED);
        state.resumes = state.parent.resumes;
    };
    child.token = tc_resource_load_register(child.ptr, provider);
    REQUIRE(child.token);
    parent.first = &child;
    child.enqueue();
    REQUIRE(parent.request(&parent.ticket) == TC_LOAD_PENDING);
    child.run();
    CHECK(state.resumes == 0);
    CHECK(parent.resumes == 1 && parent.value() == 42);
    CHECK(tc_resource_load_unregister(token));
}

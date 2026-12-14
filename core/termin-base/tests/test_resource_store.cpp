#include <tcbase/tc_resource_store.h>

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

#include "guard_main.h"

namespace {
    // Keep synchronization visible to Helgrind, which does not recognize
    // libstdc++'s atomic waits inside std::barrier.
    class Barrier {
        std::mutex mutex;
        std::condition_variable changed;
        const unsigned participants;
        unsigned waiting = 0;
        unsigned round = 0;

    public:
        explicit Barrier(unsigned count)
            : participants(count) {}

        void arrive_and_wait() {
            std::unique_lock lock(mutex);
            const auto before = round;
            if (++waiting == participants) {
                waiting = 0;
                ++round;
                changed.notify_all();
            } else {
                changed.wait(lock, [&] { return round != before; });
            }
        }
    };

    struct Payload {
        uint64_t value;
        std::atomic<int>& disposed;
    };

    void dispose(void* ptr) {
        auto* payload = static_cast<Payload*>(ptr);
        ++payload->disposed;
        delete payload;
    }

    bool matches(const tc_resource_snapshot* snapshot, uint64_t expected) {
        const auto* payload = static_cast<const Payload*>(tc_resource_snapshot_data(snapshot));
        return payload && payload->value == expected && tc_resource_snapshot_version(snapshot) == expected;
    }
} // namespace

TEST_CASE("a reader keeps a detached version after final record release") {
    tc_pool_generation_epoch epoch{};
    auto* store = tc_resource_store_create(&epoch, dispose);
    REQUIRE(store);
    auto h = tc_resource_store_declare(store, "ship");
    std::atomic<int> old{0}, fresh{0};
    REQUIRE(tc_resource_store_publish(store, h, 0, new Payload{1, old}));
    Barrier phase(2);
    bool valid = false;
    std::thread reader([&] {
        const auto* held = tc_resource_store_read(store, h);
        phase.arrive_and_wait();
        phase.arrive_and_wait();
        valid = matches(held, 1) && !tc_resource_store_acquire(store, h);
        tc_resource_snapshot_release(held);
    });
    phase.arrive_and_wait();
    CHECK(tc_resource_store_publish(store, h, 1, new Payload{2, fresh}));
    CHECK(tc_resource_store_release(store, h));
    CHECK(old.load() == 0);
    CHECK(fresh.load() == 1);
    phase.arrive_and_wait();
    reader.join();
    CHECK(valid);
    CHECK(old.load() == 1);
    CHECK(tc_resource_store_destroy(store));
}

TEST_CASE("competing reads and publications see a consistent version and payload") {
    tc_pool_generation_epoch epoch{};
    auto* store = tc_resource_store_create(&epoch, dispose);
    REQUIRE(store);
    auto h = tc_resource_store_declare(store, "ship");
    std::atomic<int> disposed{0}, errors{0};
    REQUIRE(tc_resource_store_publish(store, h, 0, new Payload{1, disposed}));
    constexpr uint64_t rounds = 1000;
    Barrier phase(3);
    auto read = [&] {
        for (uint64_t i = 1; i <= rounds; ++i) {
            phase.arrive_and_wait();
            auto weak = tc_resource_store_find(store, "ship");
            if (tc_resource_store_acquire(store, weak)) {
                const auto* snapshot = tc_resource_store_read(store, weak);
                if (!tc_resource_store_release(store, weak))
                    ++errors;
                if (!matches(snapshot, i) && !matches(snapshot, i + 1))
                    ++errors;
                tc_resource_snapshot_release(snapshot);
            } else {
                ++errors;
            }
            phase.arrive_and_wait();
        }
    };
    std::thread first(read), second(read);
    for (uint64_t i = 1; i <= rounds; ++i) {
        auto* candidate = new Payload{i + 1, disposed};
        phase.arrive_and_wait();
        if (!tc_resource_store_publish(store, h, i, candidate)) {
            delete candidate;
            ++errors;
        }
        phase.arrive_and_wait();
    }
    first.join();
    second.join();
    CHECK(errors.load() == 0);
    CHECK(tc_resource_store_release(store, h));
    CHECK(disposed.load() == rounds + 1);
    CHECK(tc_resource_store_destroy(store));
}

TEST_CASE("weak acquisition racing final release cannot resurrect or alias a replacement") {
    tc_pool_generation_epoch epoch{};
    auto* store = tc_resource_store_create(&epoch, dispose);
    REQUIRE(store);
    std::atomic<int> disposed{0}, errors{0};
    Barrier phase(2);
    tc_handle weak = TC_HANDLE_INVALID;
    constexpr int rounds = 256;
    std::thread reader([&] {
        for (int i = 0; i < rounds; ++i) {
            phase.arrive_and_wait();
            bool acquired = tc_resource_store_acquire(store, weak);
            phase.arrive_and_wait();
            if (acquired) {
                const auto* held = tc_resource_store_read(store, weak);
                if (!matches(held, 1) || !tc_resource_store_release(store, weak))
                    ++errors;
                tc_resource_snapshot_release(held);
            } else if (tc_resource_store_acquire(store, weak)) {
                ++errors;
            }
            phase.arrive_and_wait();
        }
    });
    for (int i = 0; i < rounds; ++i) {
        weak = tc_resource_store_declare(store, "ship");
        CHECK(tc_resource_store_publish(store, weak, 0, new Payload{1, disposed}));
        phase.arrive_and_wait();
        CHECK(tc_resource_store_release(store, weak));
        phase.arrive_and_wait();
        phase.arrive_and_wait();
        CHECK(!tc_resource_store_acquire(store, weak));
        CHECK(disposed.load() == i + 1);
    }
    reader.join();
    CHECK(errors.load() == 0);
    CHECK(tc_resource_store_destroy(store));
}

TEST_CASE("catalog naming never changes an existing publication or a reissued UUID") {
    tc_pool_generation_epoch epoch{};
    std::atomic<int> disposed{0};
    auto* store = tc_resource_store_create(&epoch, dispose);
    auto h = tc_resource_store_declare_named(store, "asset", "initial", false);
    REQUIRE(tc_resource_store_name_declaration(store, h, "pending"));
    CHECK(tc_handle_eq(tc_resource_store_find_name(store, "pending"), h));
    REQUIRE(tc_resource_store_publish_named(store, h, 0, new Payload{1, disposed}, "published", nullptr));
    auto duplicate = tc_resource_store_declare_named(store, "asset", "catalog", false);
    CHECK(tc_handle_eq(h, duplicate));
    CHECK(!tc_resource_store_name_declaration(store, h, "also obsolete"));
    tc_resource_record_info info{};
    REQUIRE(tc_resource_store_info(store, h, &info));
    CHECK(std::strcmp(info.name, "catalog") == 0);
    CHECK(info.version == 1);
    CHECK(tc_resource_store_release(store, duplicate));
    CHECK(tc_resource_store_release(store, h));
    CHECK(disposed == 1);
    auto next = tc_resource_store_declare_named(store, "asset", "next", false);
    CHECK(!tc_resource_store_name_declaration(store, h, "stale"));
    CHECK(tc_resource_store_unpublish(store, next));
    CHECK(!tc_resource_store_name_declaration(store, next, "gone"));
    CHECK(tc_resource_store_release(store, next));
    CHECK(tc_resource_store_destroy(store));
}

TEST_CASE("a batch validates every participant before changing either store") {
    tc_pool_generation_epoch ae{}, be{};
    auto* a = tc_resource_store_create(&ae, dispose);
    auto* b = tc_resource_store_create(&be, dispose);
    REQUIRE(a && b);
    auto x = tc_resource_store_declare(a, "x");
    auto y = tc_resource_store_declare(b, "y");
    auto dependency = tc_resource_store_declare(a, "dependency");
    std::atomic<int> disposed{0};
    REQUIRE(tc_resource_store_publish(a, dependency, 0, new Payload{1, disposed}));
    const tc_resource_snapshot *backlink = nullptr, *held = nullptr;
    tc_resource_publication items[] = {
        {b, y, 0, new Payload{1, disposed}, "first", &backlink, &held},
        {a, x, 0, new Payload{1, disposed}},
        {a, dependency, 0, nullptr},
    };
    CHECK(!tc_resource_store_publish_batch(items, 3));
    CHECK(!held && !backlink);
    CHECK(!tc_resource_store_read(a, x));
    CHECK(!tc_resource_store_read(b, y));
    CHECK(disposed == 0);
    items[2].expected_version = 1;
    auto duplicate = items[2];
    tc_resource_publication repeated[] = {items[2], duplicate};
    CHECK(!tc_resource_store_publish_batch(repeated, 2));
    REQUIRE(tc_resource_store_publish_batch(items, 3));
    CHECK(backlink == held);
    CHECK(matches(held, 1));
    CHECK(tc_resource_store_release(b, y));
    CHECK(tc_resource_store_release(a, x));
    CHECK(tc_resource_store_release(a, dependency));
    CHECK(disposed == 2);
    tc_resource_snapshot_release(held);
    CHECK(disposed == 3);
    CHECK(tc_resource_store_destroy(a));
    CHECK(tc_resource_store_destroy(b));
}

TEST_CASE("competing cross-store transactions in reverse order have one winner") {
    tc_pool_generation_epoch epochs[2]{};
    auto* a = tc_resource_store_create(&epochs[0], dispose);
    auto* b = tc_resource_store_create(&epochs[1], dispose);
    REQUIRE(a && b);
    auto x = tc_resource_store_declare(a, "x");
    auto y = tc_resource_store_declare(b, "y");
    std::atomic<int> disposed{0};
    Barrier start(2);
    bool wins[2]{};
    auto publish = [&](unsigned id) {
        tc_resource_publication pair[] = {{a, x, 0, new Payload{id, disposed}}, {b, y, 0, new Payload{id, disposed}}};
        if (id)
            std::swap(pair[0], pair[1]);
        start.arrive_and_wait();
        wins[id] = tc_resource_store_publish_batch(pair, 2);
        if (!wins[id]) {
            dispose(pair[0].payload);
            dispose(pair[1].payload);
        }
    };
    std::thread first(publish, 0), second(publish, 1);
    first.join();
    second.join();
    CHECK(wins[0] != wins[1]);
    auto* left = tc_resource_store_read(a, x);
    auto* right = tc_resource_store_read(b, y);
    REQUIRE(left && right);
    CHECK(static_cast<const Payload*>(tc_resource_snapshot_data(left))->value == unsigned(wins[1]));
    CHECK(static_cast<const Payload*>(tc_resource_snapshot_data(right))->value == unsigned(wins[1]));
    tc_resource_snapshot_release(left);
    tc_resource_snapshot_release(right);
    CHECK(tc_resource_store_release(a, x));
    CHECK(tc_resource_store_release(b, y));
    CHECK(disposed == 4);
    CHECK(tc_resource_store_destroy(a));
    CHECK(tc_resource_store_destroy(b));
}

TEST_CASE("a registry pin is unique and never consumes an external reference") {
    tc_pool_generation_epoch epoch{};
    auto* store = tc_resource_store_create(&epoch, dispose);
    REQUIRE(store);
    auto h = tc_resource_store_declare(store, "builtin");
    REQUIRE(tc_resource_store_pin(store, h));
    REQUIRE(tc_resource_store_pin(store, h));
    tc_resource_record_info info{};
    REQUIRE(tc_resource_store_info(store, h, &info));
    CHECK(info.owners == 2);
    CHECK(!tc_resource_store_destroy_pinned(store, h));
    CHECK(tc_resource_store_release(store, h));
    CHECK(!tc_resource_store_release(store, h));
    CHECK(tc_resource_store_destroy_pinned(store, h));
    CHECK(!tc_resource_store_acquire(store, h));
    CHECK(tc_resource_store_destroy(store));
}

GUARD_TEST_MAIN();

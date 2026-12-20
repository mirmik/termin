#include <tcbase/file_lock.hpp>

#include <chrono>
#include <future>
#include <optional>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "guard_main.h"

TEST_CASE("exclusive file lock reports contention, waits and releases ownership on scope exit") {
    using Mode = tc::FileLock::Mode;
    namespace fs = std::filesystem;
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = fs::temp_directory_path() / ("termin_file_lock_" + std::to_string(unique));
    const auto path = root / "locks" / "shared.lock";
    {
        tc::FileLock retry;
        std::future<std::error_code> waiter;
        {
            tc::FileLock owner;
            REQUIRE(!owner.acquire(path, Mode::Try));
            CHECK(retry.acquire(path, Mode::Try) == std::errc::resource_unavailable_try_again);
            tc::FileLock other;
            CHECK(!other.acquire(root / "independent.lock", Mode::Try));

            std::promise<void> started;
            auto ready = started.get_future();
            waiter = std::async(std::launch::async, [&, signal = std::move(started)]() mutable {
                tc::FileLock lock;
                signal.set_value();
                return lock.acquire(path, Mode::Wait);
            });
            ready.wait();
            CHECK(waiter.wait_for(std::chrono::milliseconds(25)) == std::future_status::timeout);
        }
        CHECK(!waiter.get());
        CHECK(!retry.acquire(path, Mode::Try));
    }
    CHECK(fs::is_regular_file(path));
    fs::remove_all(root);
}

#ifndef _WIN32
TEST_CASE("a child between fork and exec cannot prolong the parent's lock") {
    namespace fs = std::filesystem;
    const auto path = fs::temp_directory_path() / ("termin_file_lock_fork_" + std::to_string(getpid()));
    int barrier[2];
    pid_t child;
    {
        tc::FileLock owner;
        REQUIRE(!owner.acquire(path, tc::FileLock::Mode::Try));
        REQUIRE(pipe(barrier) == 0);
        child = fork();
        if (child == 0) {
            close(barrier[1]);
            char byte;
            const auto result = read(barrier[0], &byte, 1);
            _exit(result == 0 ? 0 : 1);
        }
        REQUIRE(child > 0);
    }

    // The child has a copy of the descriptor until it execs or exits.
    // Another build is allowed to start as soon as the owner is gone.
    {
        tc::FileLock next;
        const auto error = next.acquire(path, tc::FileLock::Mode::Try);
        close(barrier[0]);
        close(barrier[1]);
        int status = 0;
        REQUIRE(waitpid(child, &status, 0) == child);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        CHECK(!error);
    }
    fs::remove(path);
}

TEST_CASE("destroying an inherited file lock cannot release the parent's lock") {
    namespace fs = std::filesystem;
    const auto path = fs::temp_directory_path() / ("termin_file_lock_owner_" + std::to_string(getpid()));
    {
        std::optional<tc::FileLock> owner(std::in_place);
        REQUIRE(!owner->acquire(path, tc::FileLock::Mode::Try));
        const pid_t child = fork();
        if (child == 0) {
            owner.reset();
            _exit(0);
        }
        REQUIRE(child > 0);
        int status = 0;
        REQUIRE(waitpid(child, &status, 0) == child);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        tc::FileLock other;
        CHECK(other.acquire(path, tc::FileLock::Mode::Try) == std::errc::resource_unavailable_try_again);
    }
    fs::remove(path);
}
#endif

GUARD_TEST_MAIN();

#include "guard_main.h"
#include "automation_wakeup.hpp"

using namespace termin;

GUARD_TEST_MAIN();

TEST_CASE("Automation stays pending across scene worker polls and rearms during drain") {
    player::AutomationWakeup work;
    int checks = 0;
    auto state = SceneLoadState::Loading;
    const auto poll = [&] {
        return work.take_if_ready([&] {
            ++checks;
            return state;
        });
    };
    CHECK_FALSE(poll());
    CHECK_EQ(checks, 0);
    work.notify();
    work.notify();
    CHECK_FALSE(poll());
    CHECK_FALSE(poll());
    state = SceneLoadState::Ready;
    REQUIRE(poll());
    // Simulate enqueue while the first batch is executing.
    work.notify();
    CHECK(poll());
    CHECK_FALSE(poll());
    CHECK_EQ(checks, 4);
}

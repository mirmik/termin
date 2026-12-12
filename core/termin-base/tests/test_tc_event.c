#include "guard_c.h"
#include "../src/tc_event_internal.h"
#include <tcbase/tc_string.h>

static const tc_event tick = {.type = "tick"};

static void increment(const tc_event* event, void* data) {
    (void)event;
    ++*(int*)data;
}

GUARD_C_TEST(test_subscription_churn) {
    tc_event_bus* bus = tc_event_bus_create();
    GUARD_C_REQUIRE(bus);
    int calls = 0;
    tc_event_subscription first = tc_event_bus_subscribe(bus, "tick", increment, &calls);
    const size_t initial_capacity = bus->capacity;
    uint64_t last_id = first.id;
    for (int i = 0; i < 4096; ++i) {
        tc_event_subscription temporary = tc_event_bus_subscribe(bus, "tick", increment, &calls);
        GUARD_C_REQUIRE(temporary.id > last_id);
        last_id = temporary.id;
        GUARD_C_REQUIRE(tc_event_bus_unsubscribe(bus, temporary));
    }
    GUARD_C_CHECK_EQ_SIZE(1, bus->count);
    GUARD_C_CHECK_EQ_SIZE(initial_capacity, bus->capacity);
    tc_event_bus_publish(bus, &tick);
    GUARD_C_CHECK_EQ_INT(1, calls);
    GUARD_C_CHECK(tc_event_bus_unsubscribe(bus, first));
    GUARD_C_CHECK_FALSE(tc_event_bus_unsubscribe(bus, first));
    GUARD_C_CHECK_EQ_SIZE(0, bus->count);
    tc_event_bus_destroy(bus);
    return 0;
}

typedef struct {
    tc_event_bus* bus;
    tc_event_subscription first, second, added;
    char trace[32];
    size_t used;
} dispatch_state;

static void append(const tc_event* event, void* data) {
    (void)event;
    dispatch_state* state = data;
    state->trace[state->used++] = 'C';
}

static void skipped(const tc_event* event, void* data) {
    (void)event;
    dispatch_state* state = data;
    state->trace[state->used++] = 'B';
}

static void replace_next(const tc_event* event, void* data) {
    (void)event;
    dispatch_state* state = data;
    state->trace[state->used++] = 'A';
    if (tc_event_bus_unsubscribe(state->bus, state->second))
        state->added = tc_event_bus_subscribe(state->bus, "tick", append, state);
}

GUARD_C_TEST(test_subscription_during_publish) {
    dispatch_state state = {.bus = tc_event_bus_create()};
    GUARD_C_REQUIRE(state.bus);
    state.first = tc_event_bus_subscribe(state.bus, "tick", replace_next, &state);
    state.second = tc_event_bus_subscribe(state.bus, "tick", skipped, &state);
    // Force growth inside the handler while the outer iteration is live.
    while (state.bus->count < state.bus->capacity)
        GUARD_C_REQUIRE(tc_event_subscription_valid(tc_event_bus_subscribe(state.bus, "other", skipped, &state)));
    const size_t before = state.bus->count;
    tc_event_bus_publish(state.bus, &tick);
    GUARD_C_CHECK_STREQ("AC", state.trace);
    GUARD_C_CHECK_EQ_SIZE(before, state.bus->count);
    GUARD_C_CHECK(state.added.id > state.second.id);
    GUARD_C_CHECK_FALSE(tc_event_bus_unsubscribe(state.bus, state.second));
    tc_event_bus_publish(state.bus, &tick);
    GUARD_C_CHECK_STREQ("ACAC", state.trace);
    GUARD_C_CHECK(tc_event_bus_unsubscribe(state.bus, state.first));
    GUARD_C_CHECK(tc_event_bus_unsubscribe(state.bus, state.added));
    tc_event_bus_destroy(state.bus);
    return 0;
}

static void recurse(const tc_event* event, void* data) {
    dispatch_state* state = data;
    state->trace[state->used++] = 'A';
    tc_event_bus_unsubscribe(state->bus, state->first);
    tc_event_bus_publish(state->bus, event);
    state->trace[state->used++] = 'R';
}

static void destroy_bus(const tc_event* event, void* data) {
    (void)event;
    dispatch_state* state = data;
    state->trace[state->used++] = 'D';
    tc_event_bus_destroy(state->bus);
}

GUARD_C_TEST(test_nested_dispatch_defers_compaction_and_destruction) {
    dispatch_state state = {.bus = tc_event_bus_create()};
    GUARD_C_REQUIRE(state.bus);
    state.first = tc_event_bus_subscribe(state.bus, "tick", recurse, &state);
    state.second = tc_event_bus_subscribe(state.bus, "tick", skipped, &state);
    state.added = tc_event_bus_subscribe(state.bus, "tick", append, &state);
    tc_event_bus_publish(state.bus, &tick);
    GUARD_C_CHECK_STREQ("ABCRBC", state.trace);
    GUARD_C_CHECK_EQ_SIZE(2, state.bus->count);
    GUARD_C_CHECK(tc_event_bus_unsubscribe(state.bus, state.second));
    tc_event_bus_publish(state.bus, &tick);
    GUARD_C_CHECK_STREQ("ABCRBCC", state.trace);
    tc_event_bus_destroy(state.bus);

    dispatch_state destroying = {.bus = tc_event_bus_create()};
    GUARD_C_REQUIRE(destroying.bus);
    destroying.first = tc_event_bus_subscribe(destroying.bus, "tick", recurse, &destroying);
    tc_event_bus_subscribe(destroying.bus, "tick", destroy_bus, &destroying);
    tc_event_bus_subscribe(destroying.bus, "tick", skipped, &destroying);
    tc_event_bus_publish(destroying.bus, &tick);
    GUARD_C_CHECK_STREQ("ADR", destroying.trace);
    return 0;
}

int main(int argc, char** argv) {
    GUARD_C_BEGIN_ARGS(argc, argv);
    GUARD_C_RUN(test_subscription_churn);
    GUARD_C_RUN(test_subscription_during_publish);
    GUARD_C_RUN(test_nested_dispatch_defers_compaction_and_destruction);
    tc_intern_cleanup();
    return GUARD_C_END();
}

#pragma once

#include <tcbase/tc_event.h>

typedef struct tc_event_subscription_record {
    uint64_t id;
    tc_event_type type;
    tc_event_handler_fn handler;
    void* user_data;
} tc_event_subscription_record;

struct tc_event_bus {
    tc_event_subscription_record* records;
    size_t count;
    size_t capacity;
    uint64_t next_id;
    size_t dispatch_depth;
    bool destroy_requested;
    bool needs_compaction;
};

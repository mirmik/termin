#include <stdlib.h>
#include <string.h>
#include "tc_event_internal.h"
#include <tcbase/tc_log.h>
#include <tcbase/tc_string.h>

tc_event_bus* tc_event_bus_create(void) {
    tc_event_bus* bus = (tc_event_bus*)calloc(1, sizeof(tc_event_bus));
    if (!bus) {
        tc_log_error("tc_event_bus_create: allocation failed");
        return NULL;
    }
    bus->next_id = 1;
    return bus;
}

void tc_event_bus_destroy(tc_event_bus* bus) {
    if (!bus)
        return;
    if (bus->dispatch_depth) {
        bus->destroy_requested = true;
        return;
    }
    free(bus->records);
    free(bus);
}

static bool tc_event_bus_grow(tc_event_bus* bus) {
    if (bus->capacity > SIZE_MAX / sizeof(*bus->records) / 2) {
        tc_log_error("tc_event_bus_subscribe: subscription capacity overflow");
        return false;
    }
    size_t new_capacity = bus->capacity == 0 ? 8 : bus->capacity * 2;
    tc_event_subscription_record* new_records =
        (tc_event_subscription_record*)realloc(bus->records, new_capacity * sizeof(tc_event_subscription_record));
    if (!new_records) {
        tc_log_error("tc_event_bus_subscribe: cannot grow subscription table");
        return false;
    }
    bus->records = new_records;
    bus->capacity = new_capacity;
    return true;
}

tc_event_subscription
tc_event_bus_subscribe(tc_event_bus* bus, tc_event_type type, tc_event_handler_fn handler, void* user_data) {
    tc_event_subscription invalid = {0};
    if (!bus || bus->destroy_requested || !type || !handler)
        return invalid;

    tc_event_type interned_type = tc_intern_string(type);
    if (!interned_type)
        return invalid;
    if (bus->count >= bus->capacity && !tc_event_bus_grow(bus)) {
        return invalid;
    }

    uint64_t id = bus->next_id++;
    if (id == 0) {
        id = bus->next_id++;
    }

    tc_event_subscription_record* record = &bus->records[bus->count++];
    record->id = id;
    record->type = interned_type;
    record->handler = handler;
    record->user_data = user_data;

    return (tc_event_subscription){id};
}

bool tc_event_bus_unsubscribe(tc_event_bus* bus, tc_event_subscription subscription) {
    if (!bus || !tc_event_subscription_valid(subscription))
        return false;

    for (size_t i = 0; i < bus->count; ++i) {
        tc_event_subscription_record* record = &bus->records[i];
        if (record->id == subscription.id) {
            if (bus->dispatch_depth) {
                // Every active publish loop must keep its current index.
                *record = (tc_event_subscription_record){0};
                bus->needs_compaction = true;
            } else {
                memmove(record, record + 1, (bus->count - i - 1) * sizeof(*record));
                --bus->count;
            }
            return true;
        }
    }

    return false;
}

static void tc_event_bus_compact(tc_event_bus* bus) {
    size_t kept = 0;
    for (size_t i = 0; i < bus->count; ++i) {
        if (!bus->records[i].id)
            continue;
        if (kept != i)
            bus->records[kept] = bus->records[i];
        ++kept;
    }
    bus->count = kept;
    bus->needs_compaction = false;
}

void tc_event_bus_publish(tc_event_bus* bus, const tc_event* event) {
    if (!bus || bus->destroy_requested || !event || !event->type)
        return;

    tc_event_type type = tc_intern_string(event->type);
    ++bus->dispatch_depth;
    for (size_t i = 0; i < bus->count && !bus->destroy_requested; ++i) {
        tc_event_subscription_record* record = &bus->records[i];
        if (!record->handler || record->type != type) {
            continue;
        }
        record->handler(event, record->user_data);
    }
    if (--bus->dispatch_depth != 0)
        return;
    if (bus->destroy_requested)
        tc_event_bus_destroy(bus);
    else if (bus->needs_compaction)
        tc_event_bus_compact(bus);
}

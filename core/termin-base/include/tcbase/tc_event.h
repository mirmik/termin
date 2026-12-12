#ifndef TC_EVENT_H
#define TC_EVENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tcbase/tcbase_api.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef const char* tc_event_type;

typedef struct tc_event {
    tc_event_type type;
    void* source;
    const void* payload;
    size_t payload_size;
    uint64_t flags;
} tc_event;

typedef struct tc_event_bus tc_event_bus;

typedef struct tc_event_subscription {
    uint64_t id;
} tc_event_subscription;

typedef void (*tc_event_handler_fn)(const tc_event* event, void* user_data);

TCBASE_API tc_event_bus* tc_event_bus_create(void);
// During dispatch, stop delivery immediately and free the bus when the
// outermost publish returns. Access to a bus must be serialized by its owner.
TCBASE_API void tc_event_bus_destroy(tc_event_bus* bus);

TCBASE_API tc_event_subscription tc_event_bus_subscribe(tc_event_bus* bus,
                                                        tc_event_type type,
                                                        tc_event_handler_fn handler,
                                                        void* user_data);

TCBASE_API bool tc_event_bus_unsubscribe(tc_event_bus* bus, tc_event_subscription subscription);
// Synchronous, in subscription order. Unsubscribed handlers are skipped
// immediately. New subscriptions can receive the event already in progress.
// Nested publications see the same live list. Compaction preserves IDs and
// order and is deferred until the outermost publication completes.
TCBASE_API void tc_event_bus_publish(tc_event_bus* bus, const tc_event* event);

static inline bool tc_event_subscription_valid(tc_event_subscription subscription) {
    return subscription.id != 0;
}

#ifdef __cplusplus
}
#endif

#endif // TC_EVENT_H

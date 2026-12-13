#include "termin/dispatch/dispatcher.h"

#include <stdio.h>
#include <stdlib.h>

static tc_dispatch_callback_result increment(void* user_data) {
    ++*(int*)user_data;
    return TC_DISPATCH_CALLBACK_OK;
}

int main(void) {
    int value = 0;
    tc_dispatcher* dispatcher = tc_dispatcher_create();
    if (!dispatcher) {
        fputs("Failed to create a dispatcher\n", stderr);
        return EXIT_FAILURE;
    }
    tc_dispatch_ticket ticket;
    if (!tc_dispatcher_post(dispatcher, increment, NULL, &value, &ticket)) {
        fputs("Failed to enqueue the C callback\n", stderr);
        tc_dispatcher_destroy(dispatcher);
        return EXIT_FAILURE;
    }
    const tc_dispatch_stats stats = tc_dispatcher_drain(dispatcher, TC_DISPATCH_ALL);
    const bool valid = tc_dispatch_ticket_is_valid(ticket);
    const bool cancelled = tc_dispatcher_cancel(dispatcher, ticket);
    tc_dispatcher_destroy(dispatcher);
    if (!valid || cancelled || stats.executed != 1 || stats.failed || stats.internal_error || value != 1) {
        fprintf(stderr, "C dispatch failed: valid=%d cancelled=%d executed=%zu failed=%zu error=%d value=%d\n",
                valid, cancelled, stats.executed, stats.failed, stats.internal_error, value);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

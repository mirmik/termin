#pragma once

#include <tcbase/tc_pool.h>

// Both scene dimensions keep live slots in adoption order. The pool may
// relocate its storage, so only generation-checked handles connect slots.
typedef struct tc_visual_slot {
    void* item;
    tc_handle previous;
    tc_handle next;
} tc_visual_slot;

typedef struct tc_visual_order {
    tc_handle first;
    tc_handle last;
} tc_visual_order;

static inline tc_visual_slot* tc_visual_slot_at(const tc_pool* pool, tc_handle handle) {
    return tc_pool_get(pool, handle);
}

static inline void tc_visual_order_append(tc_visual_order* order, tc_pool* pool, tc_handle handle,
                                          tc_visual_slot* slot) {
    slot->previous = order->last;
    slot->next = TC_HANDLE_INVALID;
    if (tc_handle_is_invalid(order->last))
        order->first = handle;
    else
        tc_visual_slot_at(pool, order->last)->next = handle;
    order->last = handle;
}

static inline void tc_visual_order_unlink(tc_visual_order* order, tc_pool* pool, const tc_visual_slot* slot) {
    if (tc_handle_is_invalid(slot->previous))
        order->first = slot->next;
    else
        tc_visual_slot_at(pool, slot->previous)->next = slot->next;
    if (tc_handle_is_invalid(slot->next))
        order->last = slot->previous;
    else
        tc_visual_slot_at(pool, slot->next)->previous = slot->previous;
}

// A caller that invokes user code must check the scene revision before
// advancing again, as the callback can clear or grow the pool.
static inline void* tc_visual_order_next(const tc_pool* pool, tc_handle* cursor) {
    const tc_visual_slot* slot = tc_visual_slot_at(pool, *cursor);
    if (slot == NULL)
        return NULL;
    *cursor = slot->next;
    return slot->item;
}

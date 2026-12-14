#pragma once

#include <stdbool.h>
#include <stdint.h>

// Each fixed slot keeps its next generation across registry lifetimes. One
// extra value permanently retires the index instead of aliasing generation 0.
static inline bool tc_slot_generation_available(uint64_t next) {
    return next <= UINT32_MAX;
}

static inline bool tc_slot_advance_generation(uint64_t* next) {
    if (tc_slot_generation_available(*next))
        ++*next;
    return tc_slot_generation_available(*next);
}

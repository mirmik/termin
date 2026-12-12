#pragma once

#include "tc_hash_map.h"
#include <string.h>

// The pool and its indexes use zeroed allocations compatible with free().
typedef void* (*tc_calloc_fn)(size_t count, size_t size);

static inline char* tc_copy_string(const char* text, tc_calloc_fn allocate) {
    size_t size = strlen(text) + 1;
    char* copy = allocate(size, 1);
    if (copy)
        memcpy(copy, text, size);
    return copy;
}

// Insert only. An existing key or an allocation failure leaves all mappings intact.
bool tc_str_map_insert_new(tc_str_map* map, const char* key, uint64_t value, tc_calloc_fn allocate);
bool tc_u32_map_insert_new(tc_u32_map* map, uint32_t key, uint64_t value, tc_calloc_fn allocate);

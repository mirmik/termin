// Single-threaded glibc probe. Only include in the diagnostic executable.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <tgfx/resources/tc_material_registry.h>

struct Requests {
    size_t count = 0, bytes = 0, largest = 0, full_materials = 0, frees = 0;
};

static Requests* active = nullptr;

static void record_request(size_t bytes) {
    if (active) {
        ++active->count;
        active->bytes += bytes;
        active->largest = std::max(active->largest, bytes);
        active->full_materials += bytes == sizeof(tc_material);
    }
}

extern "C" {
void* __libc_malloc(size_t);
void* __libc_calloc(size_t, size_t);
void* __libc_realloc(void*, size_t);
void __libc_free(void*);

void* malloc(size_t n) noexcept {
    record_request(n);
    return __libc_malloc(n);
}
void* calloc(size_t n, size_t size) noexcept {
    record_request(n * size);
    return __libc_calloc(n, size);
}
void* realloc(void* ptr, size_t size) noexcept {
    record_request(size);
    return __libc_realloc(ptr, size);
}
void free(void* ptr) noexcept {
    if (active && ptr)
        ++active->frees;
    __libc_free(ptr);
}
}

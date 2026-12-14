// tc_texture_registry.h - Global texture storage with pool + hash table
#pragma once

#include "tgfx/resources/tc_texture.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Lifecycle (called from tc_init/tc_shutdown)
// ============================================================================

TGFX_API void tc_texture_init(void);
TGFX_API void tc_texture_shutdown(void);

// ============================================================================
// Texture operations (handle-based API)
// ============================================================================

TGFX_API tc_texture_handle tc_texture_create(const char* uuid);
// Create an anonymous attachment with one strong owner. Its final release
// destroys the record, including when a material outlives the render target.
TGFX_API tc_texture_handle tc_texture_create_transient(void);
TGFX_API tc_texture_handle tc_texture_find(const char* uuid);
TGFX_API tc_texture_handle tc_texture_find_by_name(const char* name);
TGFX_API tc_texture_handle tc_texture_get_or_create(const char* uuid);

// Canonical built-in sampled textures. These accessors lazily create the
// resources in the tc_texture registry and return the existing handle on
// subsequent calls. The registry owns their storage and releases it during
// tc_texture_shutdown().
TGFX_API tc_texture_handle tc_texture_get_white_1x1(void);
TGFX_API tc_texture_handle tc_texture_get_white_1x1_srgb(void);
TGFX_API tc_texture_handle tc_texture_get_normal_1x1(void);
TGFX_API tc_texture_handle tc_texture_declare(const char* uuid, const char* name);
TGFX_API bool tc_texture_is_loaded(tc_texture_handle h);
// Loading can replace the resource. Reacquire pointers with get(h) after
// this call. Returns false if the original handle/UUID no longer exists.
TGFX_API bool tc_texture_ensure_loaded(tc_texture_handle h);
// Borrow the payload while a record owner is alive. Registry growth preserves
// the address. Edits to the payload still require external serialization.
TGFX_API tc_texture* tc_texture_get(tc_texture_handle h);
TGFX_API bool tc_texture_is_valid(tc_texture_handle h);
// Pin the record, not a particular revision of its pixels. Release returns
// success. Ordinary unowned textures remain resident until explicitly destroyed.
TGFX_API bool tc_texture_acquire(tc_texture_handle h);
TGFX_API bool tc_texture_release_handle(tc_texture_handle h);
TGFX_API bool tc_texture_get_encoding(tc_texture_handle h, tc_texture_encoding* out);
// Explicit destruction fails while there are external owners.
TGFX_API bool tc_texture_destroy(tc_texture_handle h);
TGFX_API bool tc_texture_contains(const char* uuid);
TGFX_API size_t tc_texture_count(void);

// ============================================================================
// Texture info for debugging/inspection
// ============================================================================

typedef struct tc_texture_info {
    tc_texture_handle handle;
    char uuid[TC_UUID_SIZE];
    const char* name;
    const char* source_path;
    uint32_t ref_count;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint8_t channels;
    uint8_t format;
    uint8_t encoding;
    uint8_t is_loaded;
    uint8_t _pad[5];
    size_t memory_bytes;
} tc_texture_info;

TGFX_API tc_texture_info* tc_texture_get_all_info(size_t* count);

// ============================================================================
// Iteration
// ============================================================================

typedef bool (*tc_texture_iter_fn)(tc_texture_handle h, tc_texture* tex, void* user_data);
// Callers must exclude concurrent payload edits and destruction during iteration.
TGFX_API void tc_texture_foreach(tc_texture_iter_fn callback, void* user_data);

// ============================================================================
// Destroy hooks
// ============================================================================
//
// Retirement detaches the handle and UUID before notifying subscribers.
// Hooks can run on any executor. The slot cannot be reused until they return.
// Keep callbacks cheap and defer device work to the rendering executor.

#define TC_MAX_TEXTURE_DESTROY_HOOKS 16

typedef void (*tc_texture_destroy_hook_fn)(uint32_t pool_index, void* user_data);

// Do not edit subscriptions in a callback. Removal waits for all active
// calls to this subscription. Registration fails if the table is full.
TGFX_API bool tc_texture_registry_add_destroy_hook(tc_texture_destroy_hook_fn cb, void* user_data);
TGFX_API void tc_texture_registry_remove_destroy_hook(tc_texture_destroy_hook_fn cb, void* user_data);

// ============================================================================
// Texture data helpers
// ============================================================================

TGFX_API bool tc_texture_set_data(tc_texture* tex,
                                  const tc_texture_pixel_data* pixels,
                                  const char* name,
                                  const char* source_path);

TGFX_API void tc_texture_set_transforms(tc_texture* tex, bool flip_x, bool flip_y, bool transpose);

static inline void tc_texture_bump_version(tc_texture* tex) {
    if (tex)
        tex->header.version++;
}

#ifdef __cplusplus
}
#endif

// Strong record owners and independent immutable texture reads.
#pragma once

#include "tgfx/resources/tc_texture.h"
#include <tcbase/tc_resource_load.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Lifecycle (called from tc_init/tc_shutdown)
// ============================================================================

TGFX_API void tc_texture_init(void);
TGFX_API void tc_texture_shutdown(void);

// prepare builds a private candidate. commit must publish it against
// context->expected_version and consume it only on success. Unregister with
// tc_resource_load_unregister and join executors before registry teardown.
TGFX_API uint64_t tc_texture_register_loader(tc_resource_load_provider provider);
TGFX_API tc_resource_load_result tc_texture_request_load(tc_texture_handle h, tc_resource_load_mode mode,
                                                         const tc_resource_load_context* parent,
                                                         tc_resource_load_ticket** pending);
TGFX_API tc_resource_load_result tc_texture_enqueue_load(tc_texture_handle h, tc_resource_load_ticket** pending);

// ============================================================================
// Texture operations (handle-based API)
// ============================================================================

// create (exclusive), create_transient, get_or_create and declare return one
// strong owner. find and built-in accessors are weak. declare and
// get_or_create start empty. create installs an editable default version.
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
TGFX_API bool tc_texture_ensure_loaded(tc_texture_handle h);
TGFX_API bool tc_texture_is_valid(tc_texture_handle h);
TGFX_API bool tc_texture_unpublish(tc_texture_handle h);
// Each successful read retains one publication. read never loads. read_loaded
// may prepare synchronously. read_for_frame queues cold work without waiting.
TGFX_API const tc_texture* tc_texture_read(tc_texture_handle h);
TGFX_API const tc_texture* tc_texture_read_loaded(tc_texture_handle h);
TGFX_API const tc_texture* tc_texture_read_for_frame(tc_texture_handle h);
TGFX_API const tc_texture* tc_texture_read_retain(const tc_texture* data);
TGFX_API void tc_texture_read_release(const tc_texture* data);
TGFX_API bool tc_texture_acquire(tc_texture_handle h);
TGFX_API bool tc_texture_release_handle(tc_texture_handle h);
TGFX_API bool tc_texture_get_encoding(tc_texture_handle h, tc_texture_encoding* out);
TGFX_API bool tc_texture_is_builtin(tc_texture_handle h);
// Always rejects a live record. Built-in pins last until shutdown.
TGFX_API bool tc_texture_destroy(tc_texture_handle h);
TGFX_API uint32_t tc_texture_owner_count(tc_texture_handle h);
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
    uint32_t revision;
    uint32_t width;
    uint32_t height;
    uint8_t channels;
    uint8_t format;
    uint8_t encoding;
    uint8_t is_loaded;
    uint8_t _pad[5];
    size_t memory_bytes;
} tc_texture_info;

TGFX_API bool tc_texture_get_info(tc_texture_handle h, tc_texture_info* out);
TGFX_API tc_texture_info* tc_texture_get_all_info(size_t* count);

// ============================================================================
// Iteration
// ============================================================================

typedef bool (*tc_texture_iter_fn)(tc_texture_handle h, const tc_texture* tex, void* user_data);
// Visits resident versions only. The callback borrows the read.
TGFX_API void tc_texture_foreach(tc_texture_iter_fn callback, void* user_data);

// ============================================================================
// Destroy hooks
// ============================================================================
//
// Last release of an image, including all its sampler revisions. Its record
// may have disappeared or its index may have been reused on another executor.
// Keep callbacks cheap and defer device work to the rendering executor.

#define TC_MAX_TEXTURE_DESTROY_HOOKS 16

typedef void (*tc_texture_destroy_hook_fn)(uint32_t pool_index, uint32_t generation, uint32_t version, void* user_data);

// Do not edit subscriptions in a callback. Removal waits for all active
// calls to this subscription. Registration fails if the table is full.
TGFX_API bool tc_texture_registry_add_destroy_hook(tc_texture_destroy_hook_fn cb, void* user_data);
TGFX_API void tc_texture_registry_remove_destroy_hook(tc_texture_destroy_hook_fn cb, void* user_data);

// ============================================================================
// Texture data helpers
// ============================================================================

// Complete authored update. Input is borrowed until return. Publish compares
// against the full revision, zero for an empty declaration. No partial edits.
typedef struct tc_texture_desc {
    tc_texture_pixel_data pixels;
    const char* name;
    const char* source_path;
    tc_texture_encoding encoding;
    bool flip_x;
    bool flip_y;
    bool transpose;
    bool mipmap;
    tc_sampler_desc sampler;
} tc_texture_desc;

// A CPU image owns upload-ready levels. Borrow them only while holding its
// read. Level zero aliases the original bytes unless RGB expansion is needed.
typedef struct tc_texture_level {
    const uint8_t* data;
    size_t size;
} tc_texture_level;

typedef struct tc_texture_upload {
    const tc_texture_level* levels;
    uint32_t count;
    tc_texture_format format;
    size_t extra_bytes; // Expanded base (if any) and generated levels.
} tc_texture_upload;

TGFX_API const tc_texture_upload* tc_texture_get_upload(const tc_texture* read);

// Preparation copies the inputs and filters pixels without publishing. The
// caller owns the draft until commit (consumes even on conflict) or discard.
// Commit targets exactly the record generation and revision used by prepare.
typedef struct tc_texture_draft tc_texture_draft;
TGFX_API tc_texture_draft* tc_texture_prepare(tc_texture_handle h, uint32_t expected_revision,
                                               const tc_texture_desc* desc);
TGFX_API bool tc_texture_commit(tc_texture_draft* draft);
TGFX_API void tc_texture_discard(tc_texture_draft* draft);

// Exclusive creation, with the supplied pixels as the first publication.
// A null or empty UUID allocates a fresh identity.
TGFX_API tc_texture_handle tc_texture_create_with_data(const char* uuid, const tc_texture_desc* desc);
TGFX_API bool tc_texture_publish(tc_texture_handle h, uint32_t expected_revision, const tc_texture_desc* desc);
TGFX_API bool tc_texture_set_data(tc_texture_handle h,
                                  const tc_texture_pixel_data* pixels,
                                  const char* name,
                                  const char* source_path);
TGFX_API bool tc_texture_set_formatted_data(tc_texture_handle h,
                                            const void* data,
                                            size_t size_bytes,
                                            uint32_t width,
                                            uint32_t height,
                                            tc_texture_format format);
TGFX_API bool tc_texture_set_transforms(tc_texture_handle h, bool flip_x, bool flip_y, bool transpose);
TGFX_API bool tc_texture_set_encoding(tc_texture_handle h, tc_texture_encoding encoding);
TGFX_API bool tc_texture_set_sampler(tc_texture_handle h, const tc_sampler_desc* sampler);
TGFX_API bool
tc_texture_set_sampler_if_current(tc_texture_handle h, uint32_t expected_revision, const tc_sampler_desc* sampler);
TGFX_API bool tc_texture_set_mipmap(tc_texture_handle h, bool enable);
TGFX_API bool tc_texture_bump_version(tc_texture_handle h);
// Publish immutable allocation parameters. GPU writes to the selected image
// still require sequencing by the render graph. No implicit CPU readback.
typedef struct tc_texture_target_desc {
    tc_texture_handle handle;
    uint32_t width;
    uint32_t height;
    tc_texture_format format;
    tc_texture_encoding encoding;
    uint32_t usage;
} tc_texture_target_desc;
TGFX_API bool tc_texture_configure_targets(const tc_texture_target_desc* targets, size_t count);
TGFX_API bool tc_texture_configure_target(tc_texture_handle h,
                                          uint32_t width,
                                          uint32_t height,
                                          tc_texture_format format,
                                          tc_texture_encoding encoding,
                                          uint32_t usage);
TGFX_API tc_texture_handle tc_texture_get_dummy_shadow_1x1(void);

#ifdef __cplusplus
}
#endif

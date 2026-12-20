// The store owns identity and publication. A read owns the entire sampler
// revision. Sampler-only revisions share one GPU image identity, and changing
// upload metadata on that image shares the same immutable bytes.
#include "tgfx/resources/tc_texture_registry.h"
#include "tc_dependency_registry_internal.h"
#include "tc_texture_upload_internal.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_registry_utils.h>
#include <tcbase/tc_resource_store.h>
#include <tcbase/tc_string.h>

static _Atomic(tc_resource_store*) store;
static uint64_t loader_token;
static tc_pool_generation_epoch epoch;
static registry_mutex bootstrap = REGISTRY_MUTEX_INITIALIZER;
static uint64_t next_uuid = 1;
static dependency_hooks hooks = DEPENDENCY_HOOKS_INIT;
_Static_assert(TC_MAX_TEXTURE_DESTROY_HOOKS == sizeof(hooks.hooks) / sizeof(*hooks.hooks), "hook capacity");

typedef struct texture_pixels {
    _Atomic uint32_t refs;
    unsigned char bytes[];
} texture_pixels;

typedef struct texture_image {
    _Atomic uint32_t refs;
    texture_pixels* pixels;
    tc_texture_upload upload;
} texture_image;

typedef struct tc_texture_draft {
    tc_texture view;
    texture_image* image;
    bool rename;
    char strings[];
} texture_storage;

const tc_texture_upload* tc_texture_get_upload(const tc_texture* read) {
    if (!read || !read->data || tc_resource_snapshot_data(read->_snapshot) != read)
        return NULL;
    return &((const texture_storage*)read)->image->upload;
}

static bool retain_shared(_Atomic uint32_t* refs) {
    uint32_t count = atomic_load_explicit(refs, memory_order_relaxed);
    while (count && count < UINT32_MAX) {
        if (atomic_compare_exchange_weak_explicit(refs, &count, count + 1, memory_order_relaxed, memory_order_relaxed))
            return true;
    }
    tc_log_error("tc_texture: invalid shared reference count");
    return false;
}

static void dispose_texture(void* payload) {
    texture_storage* storage = payload;
    tc_texture* t = &storage->view;
    texture_image* image = storage->image;
    if (image && atomic_fetch_sub_explicit(&image->refs, 1, memory_order_acq_rel) == 1) {
        // A rejected draft was never visible to a device. In particular it
        // must not retire a concurrent winner with the same proposed key.
        if (t->_snapshot)
            dependency_notify(&hooks, t->pool_index, t->pool_generation, t->version);
        free((void*)image->upload.levels);
        if (image->pixels && atomic_fetch_sub_explicit(&image->pixels->refs, 1, memory_order_acq_rel) == 1)
            free(image->pixels);
        free(image);
    }
    free(storage);
}

bool tc_texture_registry_add_destroy_hook(tc_texture_destroy_hook_fn cb, void* user) {
    return dependency_add_hook(&hooks, cb, user);
}

void tc_texture_registry_remove_destroy_hook(tc_texture_destroy_hook_fn cb, void* user) {
    dependency_remove_hook(&hooks, cb, user);
}

void tc_texture_init(void) {
    registry_lock(&bootstrap);
    // An unregister callback must not initialize a new pool before close
    // has advanced the generation epoch of the detached one.
    if (!store && loader_token) {
        registry_unlock(&bootstrap);
        tc_log_error("tc_texture_init: loader teardown in progress");
        return;
    }
    if (!store)
        store = tc_resource_store_create(&epoch, dispose_texture);
    registry_unlock(&bootstrap);
}

void tc_texture_shutdown(void) {
    // Bootstrap and teardown are externally serialized. Retained versions
    // (including their strings) may outlive this entire registry epoch.
    tc_resource_store* closing = atomic_exchange(&store, NULL);
    if (!closing)
        return;
    if (loader_token)
        tc_resource_load_unregister(loader_token);
    loader_token = 0;
    tc_resource_store_close(closing);
}

uint64_t tc_texture_register_loader(tc_resource_load_provider provider) {
    if (!provider.commit) {
        tc_log_error("tc_texture_register_loader: typed commit is required");
        return 0;
    }
    tc_texture_init();
    const uint64_t token = tc_resource_load_register(store, provider);
    if (token)
        loader_token = token;
    return token;
}

tc_resource_load_result tc_texture_request_load(tc_texture_handle h, tc_resource_load_mode mode,
                                                const tc_resource_load_context* parent,
                                                tc_resource_load_ticket** pending) {
    return tc_resource_load_request(store, h, mode, parent, pending);
}

tc_resource_load_result tc_texture_enqueue_load(tc_texture_handle h, tc_resource_load_ticket** pending) {
    return tc_resource_load_enqueue(store, h, pending);
}

tc_texture_handle tc_texture_find(const char* uuid) {
    return store ? tc_resource_store_find(store, uuid) : TC_HANDLE_INVALID;
}
tc_texture_handle tc_texture_find_by_name(const char* name) {
    return store && name && *name ? tc_resource_store_find_name(store, name) : TC_HANDLE_INVALID;
}
bool tc_texture_contains(const char* uuid) {
    return !tc_handle_is_invalid(tc_texture_find(uuid));
}
size_t tc_texture_count(void) {
    return store ? tc_resource_store_count(store) : 0;
}
bool tc_texture_acquire(tc_texture_handle h) {
    return store && tc_resource_store_acquire(store, h);
}
bool tc_texture_release_handle(tc_texture_handle h) {
    return store && tc_resource_store_release(store, h);
}
bool tc_texture_is_valid(tc_texture_handle h) {
    return store && tc_resource_store_info(store, h, NULL);
}
uint32_t tc_texture_owner_count(tc_texture_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) ? info.owners : 0;
}
bool tc_texture_destroy(tc_texture_handle h) {
    if (tc_texture_is_valid(h))
        tc_log_error(
            "tc_texture_destroy: (%u,%u) has live owners, use tc_texture_release_handle", h.index, h.generation);
    return false;
}

static bool reserved(const char* uuid) {
    return !strcmp(uuid, "__white_1x1__") || !strcmp(uuid, "__white_srgb_1x1__") || !strcmp(uuid, "__normal_1x1__") ||
           !strcmp(uuid, "__dummy_shadow_1x1__");
}
bool tc_texture_is_builtin(tc_texture_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) && reserved(info.uuid);
}
bool tc_texture_unpublish(tc_texture_handle h) {
    if (tc_texture_is_builtin(h)) {
        tc_log_error("tc_texture_unpublish: built-in textures live until shutdown");
        return false;
    }
    return store && tc_resource_store_unpublish(store, h);
}

const tc_texture* tc_texture_read(tc_texture_handle h) {
    return store ? tc_resource_snapshot_data(tc_resource_store_read(store, h)) : NULL;
}
const tc_texture* tc_texture_read_retain(const tc_texture* t) {
    return t && tc_resource_snapshot_data(t->_snapshot) == t && tc_resource_snapshot_retain(t->_snapshot) ? t : NULL;
}
void tc_texture_read_release(const tc_texture* t) {
    if (t)
        tc_resource_snapshot_release(t->_snapshot);
}
bool tc_texture_is_loaded(tc_texture_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) && info.version;
}

const tc_texture* tc_texture_read_loaded(tc_texture_handle h) {
    const tc_texture* held = tc_texture_read(h);
    if (held || !store || tc_handle_is_invalid(h))
        return held;
    return tc_texture_request_load(h, TC_LOAD_ENSURE, NULL, NULL) == TC_LOAD_LOADED ? tc_texture_read(h) : NULL;
}

const tc_texture* tc_texture_read_for_frame(tc_texture_handle h) {
    const tc_texture* held = tc_texture_read(h);
    if (held || !store || tc_handle_is_invalid(h))
        return held;
    return tc_resource_load_enqueue_observed(store, h) == TC_LOAD_LOADED ? tc_texture_read(h) : NULL;
}
bool tc_texture_ensure_loaded(tc_texture_handle h) {
    const tc_texture* t = tc_texture_read_loaded(h);
    bool loaded = t != NULL;
    tc_texture_read_release(t);
    return loaded;
}
bool tc_texture_get_encoding(tc_texture_handle h, tc_texture_encoding* out) {
    if (!out)
        return false;
    const tc_texture* t = tc_texture_read(h);
    if (!t)
        return false;
    *out = (tc_texture_encoding)t->encoding;
    tc_texture_read_release(t);
    return true;
}

typedef struct texture_update {
    tc_texture next;
    const tc_texture* base;
} texture_update;

// Borrow every field from one retained version through prepare. No pointer
// into the record array ever leaves the store.
static bool begin_update(tc_texture_handle h, texture_update* update) {
    tc_resource_record_info info;
    const tc_resource_snapshot* held;
    if (!store || !tc_resource_store_read_info(store, h, &info, &held))
        return false;
    if (!info.published || info.version >= UINT32_MAX) {
        tc_resource_snapshot_release(held);
        tc_log_error("tc_texture: '%s' is unpublished or its revision space is exhausted", info.uuid);
        return false;
    }
    update->base = tc_resource_snapshot_data(held);
    tc_texture* t = &update->next;
    if (update->base) {
        *t = *update->base;
        t->_snapshot = NULL;
    } else {
        *t = (tc_texture){.pool_index = h.index,
                          .pool_generation = h.generation,
                          .name = info.name,
                          .sampler = tc_sampler_desc_default(),
                          .flip_y = 1,
                          .usage = TC_TEXTURE_USAGE_SAMPLED};
        memcpy(t->uuid, info.uuid, sizeof(t->uuid));
    }
    t->revision = (uint32_t)info.version + 1;
    return true;
}

typedef enum image_change {
    SAME_IMAGE,
    NEW_IMAGE,
    NEW_PIXELS
} image_change;

static texture_storage* prepare_update(const texture_update* u, image_change change) {
    const tc_texture* t = &u->next;
    const size_t name = t->name ? strlen(t->name) + 1 : 0;
    const size_t path = t->source_path ? strlen(t->source_path) + 1 : 0;
    if (name > SIZE_MAX - sizeof(texture_storage) || path > SIZE_MAX - sizeof(texture_storage) - name)
        return NULL;
    texture_storage* storage = malloc(sizeof(*storage) + name + path);
    if (!storage)
        return NULL;
    storage->view = *t;
    if (name)
        storage->view.name = memcpy(storage->strings, t->name, name);
    if (path)
        storage->view.source_path = memcpy(storage->strings + name, t->source_path, path);
    const texture_storage* old = (const texture_storage*)u->base;
    if (change == SAME_IMAGE) {
        if (!old || !retain_shared(&old->image->refs)) {
            free(storage);
            return NULL;
        }
        storage->image = old->image;
        return storage;
    }
    texture_image* image = storage->image = malloc(sizeof(*image));
    if (!image) {
        free(storage);
        return NULL;
    }
    atomic_init(&image->refs, 1);
    image->pixels = NULL;
    image->upload = (tc_texture_upload){0};
    ++storage->view.version;
    if (change == NEW_PIXELS) {
        size_t bytes = tc_texture_data_size(t);
        if (!bytes || bytes > SIZE_MAX - sizeof(texture_pixels) ||
            !(image->pixels = malloc(sizeof(texture_pixels) + bytes))) {
            dispose_texture(storage);
            return NULL;
        }
        atomic_init(&image->pixels->refs, 1);
        memcpy(image->pixels->bytes, t->data, bytes);
    } else if (old && old->image->pixels) {
        if (!retain_shared(&old->image->pixels->refs)) {
            dispose_texture(storage);
            return NULL;
        }
        image->pixels = old->image->pixels;
    }
    storage->view.data = image->pixels ? image->pixels->bytes : NULL;
    if (image->pixels && !tc_texture_build_levels(&storage->view, &image->upload)) {
        dispose_texture(storage);
        return NULL;
    }
    return storage;
}

static texture_storage* build_update(texture_update* u, image_change change, bool rename) {
    // The CPU upload path expands RGB8 to RGBA8 before sRGB conversion.
    // Numeric, depth and floating-point textures have no sRGB view.
    if (u->next.encoding == TC_TEXTURE_ENCODING_SRGB && u->next.format != TC_TEXTURE_RGBA8 &&
        u->next.format != TC_TEXTURE_RGB8) {
        tc_log_error("tc_texture: sRGB is unsupported for format %u", (unsigned)u->next.format);
        return NULL;
    }
    texture_storage* draft = prepare_update(u, change);
    if (draft)
        draft->rename = rename;
    else
        tc_log_error("tc_texture: cannot prepare publication for '%s'", u->next.uuid);
    return draft;
}

void tc_texture_discard(tc_texture_draft* draft) {
    if (draft)
        dispose_texture(draft);
}

bool tc_texture_commit(tc_texture_draft* draft) {
    if (!draft)
        return false;
    tc_texture* d = &draft->view;
    if (store && tc_resource_store_publish_named(store, (tc_handle){d->pool_index, d->pool_generation},
                                                d->revision - 1, draft, draft->rename ? d->name : NULL, &d->_snapshot))
        return true;
    tc_log_warn("tc_texture: rejected publication for '%s' at revision %u", d->uuid, d->revision - 1);
    tc_texture_discard(draft);
    return false;
}

static bool commit_update(texture_update* u, image_change change, const char* catalog_name) {
    // A sampler-only draft shares the old image. Hold its published read
    // through rejection so its final release always notifies device caches.
    bool ok = tc_texture_commit(build_update(u, change, catalog_name != NULL));
    tc_texture_read_release(u->base);
    return ok;
}

static bool finish_unchanged(texture_update* u, bool ok) {
    tc_texture_read_release(u->base);
    return ok;
}

tc_texture_handle tc_texture_declare(const char* uuid, const char* name) {
    tc_texture_init();
    return store ? tc_resource_store_declare_named(store, uuid, name, false) : TC_HANDLE_INVALID;
}

static tc_texture_handle create(const char* uuid, bool transient, const tc_texture_desc* desc) {
    tc_texture_init();
    if (!store)
        return TC_HANDLE_INVALID;
    char generated[TC_UUID_SIZE];
    if (!uuid || !*uuid) {
        do {
            registry_lock(&bootstrap);
            tc_generate_prefixed_uuid(generated, sizeof(generated), "tex", &next_uuid);
            registry_unlock(&bootstrap);
        } while (tc_texture_contains(generated));
        uuid = generated;
    }
    if (reserved(uuid)) {
        tc_log_error("tc_texture: use a built-in accessor for '%s'", uuid);
        return TC_HANDLE_INVALID;
    }
    tc_handle h = tc_resource_store_declare_named(store, uuid, NULL, true);
    if (tc_handle_is_invalid(h))
        return h;
    if (desc) {
        if (tc_texture_publish(h, 0, desc))
            return h;
        tc_texture_release_handle(h);
        return TC_HANDLE_INVALID;
    }
    texture_update u;
    if (begin_update(h, &u)) {
        // A concurrent publication through find/declare must never turn
        // an exclusive creation into adoption of somebody else's image.
        if (u.base) {
            tc_texture_read_release(u.base);
        } else {
            if (transient)
                u.next.storage_kind = TC_TEXTURE_STORAGE_GPU_FIRST;
            if (commit_update(&u, NEW_IMAGE, NULL))
                return h;
        }
        tc_log_error("tc_texture: failed to initialize '%s'", uuid);
    }
    tc_texture_release_handle(h);
    return TC_HANDLE_INVALID;
}
tc_texture_handle tc_texture_create(const char* uuid) {
    return create(uuid, false, NULL);
}
tc_texture_handle tc_texture_create_with_data(const char* uuid, const tc_texture_desc* desc) {
    if (!desc) {
        tc_log_error("tc_texture_create_with_data: expected a texture description");
        return TC_HANDLE_INVALID;
    }
    return create(uuid, false, desc);
}
tc_texture_handle tc_texture_create_transient(void) {
    return create(NULL, true, NULL);
}
tc_texture_handle tc_texture_get_or_create(const char* uuid) {
    // A cold catalog declaration must remain cold until the loader publishes.
    return tc_texture_declare(uuid, NULL);
}

size_t tc_texture_format_bpp(tc_texture_format format) {
    switch (format) {
    case TC_TEXTURE_RGBA8:
        return 4;
    case TC_TEXTURE_RGB8:
        return 3;
    case TC_TEXTURE_RG8:
        return 2;
    case TC_TEXTURE_R8:
        return 1;
    case TC_TEXTURE_RGBA16F:
        return 8;
    case TC_TEXTURE_RGB16F:
        return 6;
    case TC_TEXTURE_DEPTH24:
        return 4;
    case TC_TEXTURE_DEPTH32F:
        return 4;
    case TC_TEXTURE_R16F:
        return 2;
    case TC_TEXTURE_R32F:
        return 4;
    }
    return 0;
}

uint8_t tc_texture_format_channels(tc_texture_format format) {
    switch (format) {
    case TC_TEXTURE_RGBA8:
    case TC_TEXTURE_RGBA16F:
        return 4;
    case TC_TEXTURE_RGB8:
    case TC_TEXTURE_RGB16F:
        return 3;
    case TC_TEXTURE_RG8:
        return 2;
    case TC_TEXTURE_R8:
        return 1;
    case TC_TEXTURE_R16F:
    case TC_TEXTURE_R32F:
        return 1;
    case TC_TEXTURE_DEPTH24:
    case TC_TEXTURE_DEPTH32F:
        return 1;
    }
    return 0;
}

size_t tc_texture_byte_size(uint32_t width, uint32_t height, tc_texture_format format) {
    const size_t bpp = tc_texture_format_bpp(format);
    if (width == 0 || height == 0 || bpp == 0 || (size_t)width > (size_t)PTRDIFF_MAX / height / bpp)
        return 0;
    return (size_t)width * height * bpp;
}

bool tc_texture_validate_pixel_data(const tc_texture_pixel_data* pixels, tc_texture_format* out_format) {
    if (!pixels || !pixels->data || pixels->channels < 1 || pixels->channels > 4) {
        tc_log_error("tc_texture_validate_pixel_data: expected a non-null buffer with 1..4 channels");
        return false;
    }
    const tc_texture_format formats[] = {TC_TEXTURE_R8, TC_TEXTURE_RG8, TC_TEXTURE_RGB8, TC_TEXTURE_RGBA8};
    const tc_texture_format format = formats[pixels->channels - 1];
    const size_t expected = tc_texture_byte_size(pixels->width, pixels->height, format);
    if (expected == 0 || pixels->size_bytes != expected) {
        tc_log_error("tc_texture_validate_pixel_data: invalid extent/size: %ux%u channels=%u bytes=%zu expected=%zu",
                     pixels->width,
                     pixels->height,
                     (unsigned)pixels->channels,
                     pixels->size_bytes,
                     expected);
        return false;
    }
    if (out_format)
        *out_format = format;
    return true;
}

tc_sampler_desc tc_sampler_desc_default(void) {
    tc_sampler_desc sampler = {0};
    sampler.min_filter = TC_SAMPLER_FILTER_LINEAR;
    sampler.mag_filter = TC_SAMPLER_FILTER_LINEAR;
    sampler.mip_filter = TC_SAMPLER_FILTER_LINEAR;
    sampler.address_u = TC_SAMPLER_ADDRESS_REPEAT;
    sampler.address_v = TC_SAMPLER_ADDRESS_REPEAT;
    sampler.address_w = TC_SAMPLER_ADDRESS_REPEAT;
    sampler.compare_op = TC_SAMPLER_COMPARE_NEVER;
    sampler.max_anisotropy = 1.0f;
    return sampler;
}

bool tc_sampler_desc_validate(const tc_sampler_desc* sampler) {
    if (!sampler) {
        tc_log_error("tc_sampler_desc_validate: sampler is null");
        return false;
    }
    if (sampler->min_filter > TC_SAMPLER_FILTER_LINEAR || sampler->mag_filter > TC_SAMPLER_FILTER_LINEAR ||
        sampler->mip_filter > TC_SAMPLER_FILTER_LINEAR || sampler->address_u > TC_SAMPLER_ADDRESS_CLAMP_TO_BORDER ||
        sampler->address_v > TC_SAMPLER_ADDRESS_CLAMP_TO_BORDER ||
        sampler->address_w > TC_SAMPLER_ADDRESS_CLAMP_TO_BORDER || sampler->compare_enable > 1 ||
        sampler->compare_op > TC_SAMPLER_COMPARE_ALWAYS || !isfinite(sampler->max_anisotropy) ||
        sampler->max_anisotropy < 1.0f) {
        tc_log_error("tc_sampler_desc_validate: invalid sampler filters=%u/%u/%u address=%u/%u/%u compare=%u/%u "
                     "anisotropy=%g",
                     (unsigned)sampler->min_filter,
                     (unsigned)sampler->mag_filter,
                     (unsigned)sampler->mip_filter,
                     (unsigned)sampler->address_u,
                     (unsigned)sampler->address_v,
                     (unsigned)sampler->address_w,
                     (unsigned)sampler->compare_enable,
                     (unsigned)sampler->compare_op,
                     sampler->max_anisotropy);
        return false;
    }
    return true;
}

void tc_texture_compute_uuid(const void* data,
                             size_t size,
                             uint32_t width,
                             uint32_t height,
                             uint8_t channels,
                             tc_texture_encoding encoding,
                             char* uuid_out) {
    uint64_t hash = 14695981039346656037ULL;
    const uint8_t* bytes = (const uint8_t*)data;

    const uint32_t dims[3] = {width, height, channels};
    for (size_t i = 0; i < 3; i++) {
        uint32_t value = dims[i];
        for (int byte = 0; byte < 4; byte++) {
            hash ^= (uint8_t)((value >> (byte * 8)) & 0xFFu);
            hash *= 1099511628211ULL;
        }
    }

    hash ^= (uint8_t)encoding;
    hash *= 1099511628211ULL;

    if (!data && size > 0) {
        tc_log_error("tc_texture_compute_uuid: data is NULL for non-empty texture data");
        snprintf(uuid_out, 40, "%016llx", (unsigned long long)hash);
        return;
    }

    for (size_t i = 0; i < size; i++) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }

    snprintf(uuid_out, 40, "%016llx", (unsigned long long)hash);
}

static bool valid_encoding(tc_texture_encoding encoding) {
    if (encoding == TC_TEXTURE_ENCODING_LINEAR || encoding == TC_TEXTURE_ENCODING_SRGB)
        return true;
    tc_log_error("tc_texture: invalid encoding %u", (unsigned)encoding);
    return false;
}

static bool begin_cpu(tc_texture_handle h, texture_update* u) {
    if (!begin_update(h, u))
        return false;
    if (tc_texture_is_gpu_first(&u->next) || reserved(u->next.uuid)) {
        tc_log_error("tc_texture: '%s' is not a writable CPU texture", u->next.uuid);
        return finish_unchanged(u, false);
    }
    return true;
}

static void assign_pixels(tc_texture* t, const void* data, uint32_t width, uint32_t height, tc_texture_format format) {
    t->data = data;
    t->width = width;
    t->height = height;
    t->format = (uint8_t)format;
    t->channels = tc_texture_format_channels(format);
}

tc_texture_draft* tc_texture_prepare(tc_texture_handle h, uint32_t expected, const tc_texture_desc* desc) {
    tc_texture_format format;
    if (!desc || !tc_texture_validate_pixel_data(&desc->pixels, &format) || !valid_encoding(desc->encoding) ||
        !tc_sampler_desc_validate(&desc->sampler))
        return NULL;
    texture_update u;
    if (!begin_cpu(h, &u))
        return NULL;
    tc_texture* t = &u.next;
    if (expected != t->revision - 1) {
        tc_log_warn("tc_texture: stale publication for '%s', expected %u but current is %u",
                    t->uuid,
                    expected,
                    t->revision - 1);
        tc_texture_read_release(u.base);
        return NULL;
    }
    assign_pixels(t, desc->pixels.data, desc->pixels.width, desc->pixels.height, format);
    if (desc->name)
        t->name = desc->name;
    t->source_path = desc->source_path;
    t->encoding = (uint8_t)desc->encoding;
    t->flip_x = desc->flip_x;
    t->flip_y = desc->flip_y;
    t->transpose = desc->transpose;
    t->mipmap = desc->mipmap;
    t->sampler = desc->sampler;
    texture_storage* draft = build_update(&u, NEW_PIXELS, desc->name != NULL);
    tc_texture_read_release(u.base);
    return draft;
}

bool tc_texture_publish(tc_texture_handle h, uint32_t expected, const tc_texture_desc* desc) {
    return tc_texture_commit(tc_texture_prepare(h, expected, desc));
}

bool tc_texture_set_data(tc_texture_handle h, const tc_texture_pixel_data* pixels, const char* name, const char* path) {
    tc_texture_format format;
    texture_update u;
    if (!tc_texture_validate_pixel_data(pixels, &format) || !begin_cpu(h, &u))
        return false;
    assign_pixels(&u.next, pixels->data, pixels->width, pixels->height, format);
    if (name)
        u.next.name = name;
    if (path)
        u.next.source_path = path;
    return commit_update(&u, NEW_PIXELS, name);
}

bool tc_texture_set_formatted_data(
    tc_texture_handle h, const void* data, size_t bytes, uint32_t width, uint32_t height, tc_texture_format format) {
    if (!data || !bytes || bytes != tc_texture_byte_size(width, height, format)) {
        tc_log_error("tc_texture: invalid extent, format or size for formatted pixels");
        return false;
    }
    texture_update u;
    if (!begin_cpu(h, &u))
        return false;
    assign_pixels(&u.next, data, width, height, format);
    return commit_update(&u, NEW_PIXELS, NULL);
}

static bool begin_edit(tc_texture_handle h, texture_update* u) {
    if (!begin_update(h, u))
        return false;
    if (reserved(u->next.uuid)) {
        tc_log_error("tc_texture: cannot edit built-in texture '%s'", u->next.uuid);
        return finish_unchanged(u, false);
    }
    if (!u->base) {
        tc_log_error("tc_texture: cannot edit empty declaration '%s'", u->next.uuid);
        return false;
    }
    return true;
}

static bool begin_image_edit(tc_texture_handle h, texture_update* u) {
    if (!begin_edit(h, u))
        return false;
    if (tc_texture_is_gpu_first(u->base)) {
        tc_log_error("tc_texture: cannot edit this image '%s'", u->next.uuid);
        return finish_unchanged(u, false);
    }
    return true;
}

bool tc_texture_set_transforms(tc_texture_handle h, bool flip_x, bool flip_y, bool transpose) {
    texture_update u;
    if (!begin_image_edit(h, &u))
        return false;
    if (u.next.flip_x == flip_x && u.next.flip_y == flip_y && u.next.transpose == transpose)
        return finish_unchanged(&u, true);
    u.next.flip_x = flip_x;
    u.next.flip_y = flip_y;
    u.next.transpose = transpose;
    return commit_update(&u, NEW_IMAGE, NULL);
}

static bool update_sampler(tc_texture_handle h, const uint32_t* expected, const tc_sampler_desc* sampler) {
    texture_update u;
    if (!tc_sampler_desc_validate(sampler) || !begin_edit(h, &u))
        return false;
    if (expected && *expected != u.base->revision) {
        tc_log_warn("tc_texture: stale sampler edit for '%s'", u.next.uuid);
        return finish_unchanged(&u, false);
    }
    if (!memcmp(&u.next.sampler, sampler, sizeof(*sampler)))
        return finish_unchanged(&u, true);
    u.next.sampler = *sampler;
    return commit_update(&u, SAME_IMAGE, NULL);
}

bool tc_texture_set_sampler(tc_texture_handle h, const tc_sampler_desc* sampler) {
    return update_sampler(h, NULL, sampler);
}
bool tc_texture_set_sampler_if_current(tc_texture_handle h, uint32_t expected, const tc_sampler_desc* sampler) {
    return update_sampler(h, &expected, sampler);
}
bool tc_texture_set_mipmap(tc_texture_handle h, bool enable) {
    texture_update u;
    if (!begin_image_edit(h, &u))
        return false;
    if (u.next.mipmap == enable)
        return finish_unchanged(&u, true);
    u.next.mipmap = enable;
    return commit_update(&u, NEW_IMAGE, NULL);
}
bool tc_texture_set_encoding(tc_texture_handle h, tc_texture_encoding encoding) {
    texture_update u;
    if (!valid_encoding(encoding) || !begin_image_edit(h, &u))
        return false;
    if (u.next.encoding == encoding)
        return finish_unchanged(&u, true);
    u.next.encoding = (uint8_t)encoding;
    return commit_update(&u, NEW_IMAGE, NULL);
}
bool tc_texture_bump_version(tc_texture_handle h) {
    texture_update u;
    return begin_image_edit(h, &u) && commit_update(&u, NEW_IMAGE, NULL);
}

bool tc_texture_sync_to_cpu(const tc_texture* t) {
    if (tc_texture_is_gpu_first(t))
        tc_log_error("tc_texture_sync_to_cpu: GPU-first readback requires a tgfx2 device path");
    return t && t->data;
}

// A resize either changes every affected attachment or none. Unchanged
// attachments participate as guards. Ordinary ensure(color, depth) has no
// heap allocation when both image descriptions already match.
static bool prepare_target(const tc_texture_target_desc* d, tc_resource_publication* pub) {
    const uint32_t valid_usage = TC_TEXTURE_USAGE_SAMPLED | TC_TEXTURE_USAGE_COLOR_ATTACHMENT |
                                 TC_TEXTURE_USAGE_DEPTH_ATTACHMENT | TC_TEXTURE_USAGE_COPY_SRC |
                                 TC_TEXTURE_USAGE_COPY_DST;
    const bool depth = d->format == TC_TEXTURE_DEPTH24 || d->format == TC_TEXTURE_DEPTH32F;
    if (!tc_texture_byte_size(d->width, d->height, d->format) || !valid_encoding(d->encoding) || !d->usage ||
        (d->usage & ~valid_usage) || (d->encoding == TC_TEXTURE_ENCODING_SRGB && d->format != TC_TEXTURE_RGBA8) ||
        (d->usage & (depth ? TC_TEXTURE_USAGE_COLOR_ATTACHMENT : TC_TEXTURE_USAGE_DEPTH_ATTACHMENT))) {
        tc_log_error("tc_texture: invalid GPU attachment %ux%u format %u usage %u",
                     d->width,
                     d->height,
                     (unsigned)d->format,
                     d->usage);
        return false;
    }
    texture_update u;
    if (!begin_edit(d->handle, &u))
        return false;
    tc_texture* t = &u.next;
    if (!tc_texture_is_gpu_first(t)) {
        tc_log_error("tc_texture: '%s' is not a transient GPU attachment", t->uuid);
        return finish_unchanged(&u, false);
    }
    *pub = (tc_resource_publication){.store = store, .handle = d->handle, .expected_version = u.base->revision};
    if (t->width == d->width && t->height == d->height && t->format == d->format && t->encoding == d->encoding &&
        t->usage == d->usage)
        return finish_unchanged(&u, true);
    assign_pixels(t, NULL, d->width, d->height, d->format);
    t->encoding = (uint8_t)d->encoding;
    t->usage = d->usage;
    texture_storage* candidate = prepare_update(&u, NEW_IMAGE);
    tc_texture_read_release(u.base);
    if (!candidate) {
        tc_log_error("tc_texture: attachment allocation failed");
        return false;
    }
    pub->payload = candidate;
    pub->backlink = &candidate->view._snapshot;
    return true;
}

bool tc_texture_configure_targets(const tc_texture_target_desc* targets, size_t count) {
    if (!targets || !count)
        return false;
    tc_resource_publication local[2] = {0};
    tc_resource_publication* items = count <= 2 ? local : calloc(count, sizeof(*items));
    if (!items) {
        tc_log_error("tc_texture: cannot prepare attachment batch");
        return false;
    }
    bool changed = false;
    bool ok = true;
    for (size_t i = 0; i < count; ++i) {
        if (!prepare_target(&targets[i], &items[i])) {
            ok = false;
            break;
        }
        changed |= items[i].payload != NULL;
    }
    if (ok && changed)
        ok = tc_resource_store_publish_batch(items, count);
    if (!ok) {
        for (size_t i = 0; i < count; ++i)
            if (items[i].payload)
                dispose_texture(items[i].payload);
    }
    if (items != local)
        free(items);
    return ok;
}
bool tc_texture_configure_target(tc_texture_handle h,
                                 uint32_t width,
                                 uint32_t height,
                                 tc_texture_format format,
                                 tc_texture_encoding encoding,
                                 uint32_t usage) {
    const tc_texture_target_desc target = {h, width, height, format, encoding, usage};
    return tc_texture_configure_targets(&target, 1);
}

static tc_handle builtin(const char* uuid, const void* data, tc_texture_format format, tc_texture_encoding encoding) {
    tc_handle h = tc_texture_declare(uuid, NULL);
    if (tc_handle_is_invalid(h))
        return h;
    // Competing first callers all own the declaration and only one publishes.
    // Never return a weak handle to the empty interval before publication.
    texture_update u;
    bool ok = begin_update(h, &u);
    if (ok && !u.base) {
        assign_pixels(&u.next, data, 1, 1, format);
        u.next.name = uuid;
        u.next.flip_y = 0;
        u.next.encoding = (uint8_t)encoding;
        if (format == TC_TEXTURE_DEPTH24) {
            tc_sampler_desc* sampler = &u.next.sampler;
            sampler->address_u = sampler->address_v = sampler->address_w = TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE;
            sampler->compare_enable = 1;
            sampler->compare_op = TC_SAMPLER_COMPARE_LESS_EQUAL;
        }
        ok = commit_update(&u, NEW_PIXELS, uuid) || tc_texture_is_loaded(h);
    } else if (ok) {
        tc_texture_read_release(u.base);
    }
    ok = ok && tc_resource_store_pin(store, h);
    tc_texture_release_handle(h);
    if (!ok)
        tc_log_error("tc_texture: cannot initialize built-in '%s'", uuid);
    return ok ? h : TC_HANDLE_INVALID;
}

tc_texture_handle tc_texture_get_white_1x1(void) {
    static const uint8_t pixel[4] = {255, 255, 255, 255};
    return builtin("__white_1x1__", pixel, TC_TEXTURE_RGBA8, TC_TEXTURE_ENCODING_LINEAR);
}

tc_texture_handle tc_texture_get_white_1x1_srgb(void) {
    static const uint8_t pixel[4] = {255, 255, 255, 255};
    return builtin("__white_srgb_1x1__", pixel, TC_TEXTURE_RGBA8, TC_TEXTURE_ENCODING_SRGB);
}

tc_texture_handle tc_texture_get_normal_1x1(void) {
    // Binary16 represents (0.5, 0.5, 1, 1) exactly. An 8-bit UNORM
    // midpoint tilts both tangent components by 1/255 at grazing light.
    static const uint16_t pixel[4] = {0x3800, 0x3800, 0x3c00, 0x3c00};
    return builtin("__normal_1x1__", pixel, TC_TEXTURE_RGBA16F, TC_TEXTURE_ENCODING_LINEAR);
}

tc_texture_handle tc_texture_get_dummy_shadow_1x1(void) {
    const float depth = 1.0f;
    return builtin("__dummy_shadow_1x1__", &depth, TC_TEXTURE_DEPTH24, TC_TEXTURE_ENCODING_LINEAR);
}

void tc_texture_foreach(tc_texture_iter_fn callback, void* user) {
    if (!store || !callback)
        return;
    size_t count = 0;
    tc_handle* handles = tc_resource_store_handles(store, &count);
    for (size_t i = 0; i < count; ++i) {
        const tc_texture* t = tc_texture_read(handles[i]);
        if (!t)
            continue;
        const bool more = callback(handles[i], t, user);
        tc_texture_read_release(t);
        if (!more)
            break;
    }
    tc_resource_store_free_handles(handles);
}

bool tc_texture_get_info(tc_texture_handle h, tc_texture_info* out) {
    tc_resource_record_info info;
    const tc_resource_snapshot* held;
    if (!store || !out || !tc_resource_store_read_info(store, h, &info, &held))
        return false;
    *out = (tc_texture_info){.handle = h, .name = info.name, .ref_count = info.owners};
    memcpy(out->uuid, info.uuid, sizeof(out->uuid));
    const tc_texture* t = tc_resource_snapshot_data(held);
    if (t) {
        out->source_path = t->source_path ? tc_intern_string(t->source_path) : NULL;
        out->revision = t->revision;
        out->version = t->version;
        out->width = t->width;
        out->height = t->height;
        out->channels = t->channels;
        out->format = t->format;
        out->encoding = t->encoding;
        out->is_loaded = 1;
        out->memory_bytes = t->data ? tc_texture_data_size(t) + tc_texture_get_upload(t)->extra_bytes : 0;
        tc_resource_snapshot_release(held);
    }
    return true;
}

tc_texture_info* tc_texture_get_all_info(size_t* count) {
    if (!count)
        return NULL;
    *count = 0;
    if (!store)
        return NULL;
    size_t n = 0;
    tc_handle* handles = tc_resource_store_handles(store, &n);
    tc_texture_info* result = n ? calloc(n, sizeof(*result)) : NULL;
    if (result) {
        for (size_t i = 0; i < n; ++i)
            if (tc_texture_get_info(handles[i], &result[*count]))
                ++*count;
    } else if (n) {
        tc_log_error("tc_texture_get_all_info: allocation failed");
    }
    tc_resource_store_free_handles(handles);
    return result;
}

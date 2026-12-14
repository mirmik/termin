// tc_texture_registry.c - Texture registry with pool + hash table
#include "tgfx/resources/tc_texture_registry.h"
#include "tc_dependency_registry_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>
#include <tcbase/tc_pool.h>
#include <tcbase/tc_registry_utils.h>
#include <tcbase/tc_resource_map.h>
#include <tcbase/tc_string.h>

// ============================================================================
// Global state
// ============================================================================

static dependency_registry textures = DEPENDENCY_REGISTRY_INIT;

typedef struct texture_record {
    tc_texture data;
    bool transient;
} texture_record;

static void texture_free_data(tc_texture* tex) {
    if (!tex)
        return;
    if (tex->data) {
        free(tex->data);
        tex->data = NULL;
    }
}

// ============================================================================
// Lifecycle
// ============================================================================

static bool tex_init_locked(void) {
    return dependency_init_locked(&textures);
}

void tc_texture_init(void) {
    dependency_lock(&textures);
    bool ok = tex_init_locked();
    dependency_unlock(&textures);
    if (!ok)
        tc_log_error("tc_texture_init: failed to initialize registry");
}

void tc_texture_shutdown(void) {
    for (uint32_t i = 0; i < textures.pool.capacity; ++i) {
        tc_texture* tex = dependency_at_locked(&textures, i);
        if (tex) {
            texture_free_data(tex);
            free(tex);
        }
    }
    dependency_shutdown(&textures);
}

// ============================================================================
// Handle-based API
// ============================================================================

static tc_texture_handle tex_create(const char* uuid, const char* name, bool loaded, bool exclusive, bool transient) {
    if (uuid && strlen(uuid) >= TC_UUID_SIZE) {
        tc_log_error("tc_texture_create: UUID too long");
        return TC_HANDLE_INVALID;
    }
    texture_record* record = calloc(1, sizeof(*record));
    if (!record) {
        tc_log_error("tc_texture_create: allocation failed");
        return TC_HANDLE_INVALID;
    }
    record->transient = transient;
    tc_texture* tex = &record->data;
    tex->header.ref_count = transient ? 1 : 0;
    tex->header.version = loaded ? 1 : 0;
    tex->header.is_loaded = loaded;
    tex->header.name = name && *name ? tc_intern_string(name) : NULL;
    tex->flip_y = 1;
    tex->encoding = TC_TEXTURE_ENCODING_LINEAR;
    tex->sampler = tc_sampler_desc_default();
    tex->storage_kind = TC_TEXTURE_STORAGE_CPU_FIRST;
    tex->usage = TC_TEXTURE_USAGE_SAMPLED;

    const char* error = NULL;
    dependency_lock(&textures);
    if (!tex_init_locked()) {
        dependency_unlock(&textures);
        free(tex);
        tc_log_error("tc_texture_create: initialization failed");
        return TC_HANDLE_INVALID;
    }
    if (uuid && *uuid) {
        tc_handle existing = dependency_lookup_locked(&textures, textures.uuids, uuid);
        if (!tc_handle_is_invalid(existing)) {
            dependency_unlock(&textures);
            free(tex);
            if (exclusive)
                tc_log_warn("tc_texture_create: uuid '%s' already exists", uuid);
            return exclusive ? TC_HANDLE_INVALID : existing;
        }
        memcpy(tex->header.uuid, uuid, strlen(uuid) + 1);
    } else {
        do {
            tc_generate_prefixed_uuid(tex->header.uuid, sizeof(tex->header.uuid), "tex", &textures.next_uuid);
        } while (tc_resource_map_contains(textures.uuids, tex->header.uuid));
    }
    tc_handle h = dependency_insert_locked(&textures, tex->header.uuid, tex, &error);
    tex->header.pool_index = h.index;
    tex->pool_generation = h.generation;
    dependency_unlock(&textures);
    if (error) {
        free(tex);
        tc_log_error("tc_texture_create: %s", error);
    }
    return h;
}

tc_texture_handle tc_texture_create(const char* uuid) {
    return tex_create(uuid, NULL, true, true, false);
}

tc_texture_handle tc_texture_create_transient(void) {
    return tex_create(NULL, NULL, true, true, true);
}

tc_texture_handle tc_texture_find(const char* uuid) {
    return dependency_find(&textures, uuid);
}

tc_texture_handle tc_texture_find_by_name(const char* name) {
    if (!name)
        return TC_HANDLE_INVALID;
    tc_handle h = TC_HANDLE_INVALID;
    dependency_lock(&textures);
    for (uint32_t i = 0; i < textures.pool.capacity; ++i) {
        tc_texture* tex = dependency_at_locked(&textures, i);
        if (tex && tex->header.name && strcmp(tex->header.name, name) == 0) {
            h = (tc_handle){i, textures.pool.generations[i]};
            break;
        }
    }
    dependency_unlock(&textures);
    return h;
}

tc_texture_handle tc_texture_get_or_create(const char* uuid) {
    if (!uuid || !*uuid) {
        tc_log_warn("tc_texture_get_or_create: empty UUID");
        return TC_HANDLE_INVALID;
    }
    tc_handle existing = tc_texture_find(uuid);
    return tc_handle_is_invalid(existing) ? tex_create(uuid, NULL, true, false, false) : existing;
}

static tc_texture_handle
tc_texture_get_builtin_rgba8(const char* uuid, const uint8_t pixel[4], tc_texture_encoding encoding) {
    tc_texture_handle handle = tc_texture_find(uuid);
    if (!tc_texture_handle_is_invalid(handle)) {
        return handle;
    }

    handle = tc_texture_create(uuid);
    tc_texture* texture = tc_texture_get(handle);
    if (!texture) {
        tc_log(TC_LOG_ERROR, "tc_texture: failed to create built-in texture '%s'", uuid);
        return tc_texture_handle_invalid();
    }

    const tc_texture_pixel_data pixels = {pixel, 4, 1, 1, 4};
    if (!tc_texture_set_data(texture, &pixels, uuid, NULL)) {
        tc_log(TC_LOG_ERROR, "tc_texture: failed to initialize built-in texture '%s'", uuid);
        tc_texture_destroy(handle);
        return tc_texture_handle_invalid();
    }
    tc_texture_set_transforms(texture, false, false, false);
    if (!tc_texture_set_encoding(texture, encoding)) {
        tc_log(TC_LOG_ERROR, "tc_texture: failed to set built-in texture '%s' encoding", uuid);
        tc_texture_destroy(handle);
        return tc_texture_handle_invalid();
    }
    return handle;
}

tc_texture_handle tc_texture_get_white_1x1(void) {
    static const uint8_t pixel[4] = {255, 255, 255, 255};
    return tc_texture_get_builtin_rgba8("__white_1x1__", pixel, TC_TEXTURE_ENCODING_LINEAR);
}

tc_texture_handle tc_texture_get_white_1x1_srgb(void) {
    static const uint8_t pixel[4] = {255, 255, 255, 255};
    return tc_texture_get_builtin_rgba8("__white_srgb_1x1__", pixel, TC_TEXTURE_ENCODING_SRGB);
}

tc_texture_handle tc_texture_get_normal_1x1(void) {
    static const uint8_t pixel[4] = {128, 128, 255, 255};
    return tc_texture_get_builtin_rgba8("__normal_1x1__", pixel, TC_TEXTURE_ENCODING_LINEAR);
}

// ============================================================================
// Lazy loading API
// ============================================================================

tc_texture_handle tc_texture_declare(const char* uuid, const char* name) {
    if (!uuid || !*uuid) {
        tc_log_warn("tc_texture_declare: empty UUID");
        return TC_HANDLE_INVALID;
    }
    tc_handle existing = tc_texture_find(uuid);
    return tc_handle_is_invalid(existing) ? tex_create(uuid, name, false, false, false) : existing;
}

bool tc_texture_is_loaded(tc_texture_handle h) {
    tc_texture* tex = tc_texture_get(h);
    if (!tex)
        return false;
    return tex->header.is_loaded != 0;
}

bool tc_texture_ensure_loaded(tc_texture_handle h) {
    tc_texture* tex = tc_texture_get(h);
    if (!tex)
        return false;
    if (tex->header.is_loaded)
        return true;

    // Loading may grow the registry or destroy/recreate this resource. Keep
    // identity outside the pool and never retain a pool pointer across it.
    char uuid[TC_UUID_SIZE];
    memcpy(uuid, tex->header.uuid, sizeof(uuid));
    const bool success = tc_resource_request_load(uuid);
    tex = tc_texture_get(h);
    if (!tex || strcmp(tex->header.uuid, uuid) != 0) {
        tc_log(TC_LOG_ERROR, "tc_texture_ensure_loaded: resource '%s' disappeared or changed identity during load", uuid);
        return false;
    }
    if (!success) {
        tc_log(TC_LOG_ERROR, "tc_texture_ensure_loaded: resource loader failed for '%s'", uuid);
        return false;
    }
    tex->header.is_loaded = 1;
    return true;
}

tc_texture* tc_texture_get(tc_texture_handle h) {
    return dependency_get(&textures, h, "tc_texture");
}

bool tc_texture_is_valid(tc_texture_handle h) {
    return dependency_get(&textures, h, NULL) != NULL;
}

bool tc_texture_acquire(tc_texture_handle h) {
    dependency_lock(&textures);
    tc_texture* tex = dependency_get_locked(&textures, h);
    const bool exhausted = tex && tex->header.ref_count == UINT32_MAX;
    const bool acquired = tex && !exhausted;
    if (acquired)
        ++tex->header.ref_count;
    dependency_unlock(&textures);
    if (exhausted)
        tc_log_error("tc_texture_acquire: reference count exhausted");
    return acquired;
}

static void texture_retire_and_unlock(tc_texture_handle h, tc_texture* tex) {
    dependency_retire_and_unlock(&textures, h, tex->header.uuid);
    texture_free_data(tex);
    free(tex);
}

// Called with a validated nonzero owner count. A raw pointer can also refer
// to a stand-alone texture, which has no private record or retirement policy.
static bool texture_release_and_unlock(tc_texture* tex) {
    const bool last = --tex->header.ref_count == 0;
    const tc_texture_handle h = {tex->header.pool_index, tex->pool_generation};
    if (last && dependency_get_locked(&textures, h) == tex && ((texture_record*)tex)->transient)
        texture_retire_and_unlock(h, tex);
    else
        dependency_unlock(&textures);
    return last;
}

bool tc_texture_release_handle(tc_texture_handle h) {
    dependency_lock(&textures);
    tc_texture* tex = dependency_get_locked(&textures, h);
    if (!tex || !tex->header.ref_count) {
        dependency_unlock(&textures);
        if (tex)
            tc_log_error("tc_texture_release_handle: no owner for (%u,%u)", h.index, h.generation);
        return false;
    }
    texture_release_and_unlock(tex);
    return true;
}

bool tc_texture_get_encoding(tc_texture_handle h, tc_texture_encoding* out) {
    if (!out)
        return false;
    dependency_lock(&textures);
    tc_texture* tex = dependency_get_locked(&textures, h);
    if (tex)
        *out = (tc_texture_encoding)tex->encoding;
    dependency_unlock(&textures);
    return tex != NULL;
}

bool tc_texture_destroy(tc_texture_handle h) {
    dependency_lock(&textures);
    tc_texture* tex = dependency_get_locked(&textures, h);
    if (!tex || tex->header.ref_count > 0) {
        dependency_unlock(&textures);
        if (tex)
            tc_log_error("tc_texture_destroy: (%u,%u) has live owners", h.index, h.generation);
        return false;
    }
    texture_retire_and_unlock(h, tex);
    return true;
}

bool tc_texture_registry_add_destroy_hook(tc_texture_destroy_hook_fn cb, void* user_data) {
    return dependency_add_hook(&textures, cb, user_data);
}

void tc_texture_registry_remove_destroy_hook(tc_texture_destroy_hook_fn cb, void* user_data) {
    dependency_remove_hook(&textures, cb, user_data);
}

bool tc_texture_contains(const char* uuid) {
    return !tc_handle_is_invalid(tc_texture_find(uuid));
}

size_t tc_texture_count(void) {
    return dependency_count(&textures);
}

// ============================================================================
// Helper functions
// ============================================================================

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

// ============================================================================
// Reference counting
// ============================================================================

void tc_texture_add_ref(tc_texture* tex) {
    if (!tex)
        return;
    dependency_lock(&textures);
    bool exhausted = tex->header.ref_count == UINT32_MAX;
    if (!exhausted)
        ++tex->header.ref_count;
    dependency_unlock(&textures);
    if (exhausted)
        tc_log_error("tc_texture_add_ref: reference count exhausted");
}

bool tc_texture_release(tc_texture* tex) {
    if (!tex)
        return false;
    dependency_lock(&textures);
    if (!tex->header.ref_count) {
        dependency_unlock(&textures);
        tc_log_warn("tc_texture_release: no owner");
        return false;
    }
    return texture_release_and_unlock(tex);
}

// ============================================================================
// Texture data helpers
// ============================================================================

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
                     pixels->width, pixels->height, (unsigned)pixels->channels, pixels->size_bytes, expected);
        return false;
    }
    if (out_format)
        *out_format = format;
    return true;
}

bool tc_texture_set_data(tc_texture* tex,
                         const tc_texture_pixel_data* pixels,
                         const char* name,
                         const char* source_path) {
    tc_texture_format format;
    if (!tex) {
        tc_log_error("tc_texture_set_data: texture is null");
        return false;
    }
    if (!tc_texture_validate_pixel_data(pixels, &format))
        return false;

    void* new_data = malloc(pixels->size_bytes);
    if (!new_data) {
        tc_log_error("tc_texture_set_data: allocation failed for %zu bytes", pixels->size_bytes);
        return false;
    }
    memcpy(new_data, pixels->data, pixels->size_bytes);

    if (tex->data)
        free(tex->data);

    tex->data = new_data;
    tex->width = pixels->width;
    tex->height = pixels->height;
    tex->channels = pixels->channels;
    tex->format = (uint8_t)format;
    tex->header.is_loaded = 1;
    tex->header.version++;

    if (name) {
        tex->header.name = tc_intern_string(name);
    }
    if (source_path) {
        tex->source_path = tc_intern_string(source_path);
    }

    return true;
}

void tc_texture_set_transforms(tc_texture* tex, bool flip_x, bool flip_y, bool transpose) {
    if (!tex)
        return;
    tex->flip_x = flip_x ? 1 : 0;
    tex->flip_y = flip_y ? 1 : 0;
    tex->transpose = transpose ? 1 : 0;
    tex->header.version++;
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
                     (unsigned)sampler->min_filter, (unsigned)sampler->mag_filter, (unsigned)sampler->mip_filter,
                     (unsigned)sampler->address_u, (unsigned)sampler->address_v, (unsigned)sampler->address_w,
                     (unsigned)sampler->compare_enable, (unsigned)sampler->compare_op, sampler->max_anisotropy);
        return false;
    }
    return true;
}

bool tc_texture_set_sampler(tc_texture* tex, const tc_sampler_desc* sampler) {
    if (!tex) {
        tc_log_error("tc_texture_set_sampler: texture is null");
        return false;
    }
    if (!tc_sampler_desc_validate(sampler)) {
        tc_log_error("tc_texture_set_sampler: invalid sampler for texture '%s'", tex->header.uuid);
        return false;
    }
    tex->sampler = *sampler;
    return true;
}

void tc_texture_set_mipmap(tc_texture* tex, bool enable) {
    if (!tex) {
        tc_log_error("tc_texture_set_mipmap: texture is null");
        return;
    }
    const uint8_t value = enable ? 1 : 0;
    if (tex->mipmap == value)
        return;
    tex->mipmap = value;
    tex->header.version++;
}

void tc_texture_set_storage_kind(tc_texture* tex, tc_texture_storage_kind kind) {
    if (!tex)
        return;
    if (tex->storage_kind == (uint8_t)kind)
        return;
    tex->storage_kind = (uint8_t)kind;
    // Bump version: tgfx2 device caches key on (pool_index, version),
    // so changing storage kind after creation must force re-allocation
    // of the backing GPU image with the new flags.
    tex->header.version++;
}

void tc_texture_set_usage(tc_texture* tex, uint32_t usage) {
    if (!tex)
        return;
    if (tex->usage == usage)
        return;
    tex->usage = usage;
    // Bump version — usage drives VkImageUsageFlags on Vulkan and the
    // GL_TEXTURE_2D allocation path on GL; cached handles built with
    // the old flags must be invalidated.
    tex->header.version++;
}

bool tc_texture_set_encoding(tc_texture* tex, tc_texture_encoding encoding) {
    if (!tex)
        return false;
    if (encoding != TC_TEXTURE_ENCODING_LINEAR && encoding != TC_TEXTURE_ENCODING_SRGB) {
        tc_log(TC_LOG_ERROR,
               "tc_texture_set_encoding: unsupported encoding %u for texture '%s'",
               (unsigned)encoding,
               tex->header.name ? tex->header.name : tex->header.uuid);
        return false;
    }
    dependency_lock(&textures);
    if (tex->encoding != (uint8_t)encoding) {
        tex->encoding = (uint8_t)encoding;
        tex->header.version++;
    }
    dependency_unlock(&textures);
    return true;
}

void tc_texture_set_size_format(tc_texture* tex, uint32_t width, uint32_t height, tc_texture_format format) {
    if (!tex)
        return;
    if (tc_texture_byte_size(width, height, format) == 0) {
        tc_log_error("tc_texture_set_size_format: invalid extent/format %ux%u/%u", width, height, (unsigned)format);
        return;
    }
    if (tex->width != width || tex->height != height || tex->format != (uint8_t)format) {
        free(tex->data);
        tex->data = NULL;
    }
    tex->width = width;
    tex->height = height;
    tex->format = (uint8_t)format;
    tex->channels = tc_texture_format_channels(format);
    tex->header.is_loaded = 1;
    tex->header.version++;
}

// ============================================================================
// UUID computation
// ============================================================================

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

// ============================================================================
// Iteration
// ============================================================================

// Legacy mutable traversal requires external ownership of the visited
// objects. Snapshot handles so callbacks may grow the pool or remove peers.
void tc_texture_foreach(tc_texture_iter_fn callback, void* user_data) {
    if (!callback)
        return;
    dependency_lock(&textures);
    size_t n = textures.pool.count;
    tc_handle* handles = n ? calloc(n, sizeof(*handles)) : NULL;
    size_t count = 0;
    if (handles) {
        for (uint32_t i = 0; i < textures.pool.capacity; ++i)
            if (dependency_at_locked(&textures, i))
                handles[count++] = (tc_handle){i, textures.pool.generations[i]};
    }
    dependency_unlock(&textures);
    if (n && !handles)
        tc_log_error("tc_texture_foreach: handle allocation failed");
    for (size_t i = 0; i < count; ++i) {
        tc_texture* data = dependency_get(&textures, handles[i], NULL);
        if (data && !callback(handles[i], data, user_data))
            break;
    }
    free(handles);
}

// ============================================================================
// Info collection
// ============================================================================

typedef struct {
    tc_texture_info* infos;
    size_t count;
} info_collector;

static bool collect_texture_info(tc_texture_handle h, tc_texture* tex, void* user_data) {
    info_collector* collector = (info_collector*)user_data;

    tc_texture_info* info = &collector->infos[collector->count++];
    info->handle = h;
    strncpy(info->uuid, tex->header.uuid, sizeof(info->uuid) - 1);
    info->uuid[sizeof(info->uuid) - 1] = '\0';
    info->name = tex->header.name;
    info->source_path = tex->source_path;
    info->ref_count = tex->header.ref_count;
    info->version = tex->header.version;
    info->width = tex->width;
    info->height = tex->height;
    info->channels = tex->channels;
    info->format = tex->format;
    info->encoding = tex->encoding;
    info->is_loaded = tex->header.is_loaded;
    info->memory_bytes = tex->data ? tc_texture_data_size(tex) : 0;

    return true;
}

// ============================================================================
// GPU sync
// ============================================================================

bool tc_texture_sync_to_cpu(tc_texture* tex) {
    if (!tex)
        return false;

    // CPU-first textures already have data on CPU
    if (tex->storage_kind == TC_TEXTURE_STORAGE_CPU_FIRST)
        return true;

    static bool warned_gpu_first_readback_removed = false;
    if (!warned_gpu_first_readback_removed) {
        tc_log(TC_LOG_ERROR, "tc_texture_sync_to_cpu: GPU-first readback requires a tgfx2 device path");
        warned_gpu_first_readback_removed = true;
    }
    return false;
}

tc_texture_info* tc_texture_get_all_info(size_t* count) {
    if (!count)
        return NULL;
    dependency_lock(&textures);
    size_t n = textures.pool.count;
    tc_texture_info* infos = n ? calloc(n, sizeof(*infos)) : NULL;
    info_collector collector = {infos, 0};
    if (infos) {
        for (uint32_t i = 0; i < textures.pool.capacity; ++i) {
            tc_texture* data = dependency_at_locked(&textures, i);
            if (data)
                collect_texture_info((tc_handle){i, textures.pool.generations[i]}, data, &collector);
        }
    }
    dependency_unlock(&textures);
    if (n && !infos)
        tc_log_error("tc_texture_get_all_info: allocation failed");
    *count = collector.count;
    return infos;
}

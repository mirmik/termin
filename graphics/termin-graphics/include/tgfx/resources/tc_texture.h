// tc_texture.h - Texture data structures
#pragma once

#include "tgfx/tc_handle.h"
#include "tgfx/texture_encoding.h"
#include "tgfx/tgfx_api.h"
#include <stdbool.h>
#include <stdint.h>
#include <tcbase/tc_resource.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Texture handle - safe reference to texture in pool
// ============================================================================

TC_DEFINE_HANDLE(tc_texture_handle)

// ============================================================================
// Texture format
// ============================================================================

typedef enum tc_texture_format {
    TC_TEXTURE_RGBA8 = 0,    // 4 channels, 8 bits each
    TC_TEXTURE_RGB8 = 1,     // 3 channels, 8 bits each
    TC_TEXTURE_RG8 = 2,      // 2 channels, 8 bits each
    TC_TEXTURE_R8 = 3,       // 1 channel, 8 bits
    TC_TEXTURE_RGBA16F = 4,  // 4 channels, 16-bit float
    TC_TEXTURE_RGB16F = 5,   // 3 channels, 16-bit float
    TC_TEXTURE_DEPTH24 = 6,  // depth texture, 24 bits (for shadow maps)
    TC_TEXTURE_DEPTH32F = 7, // depth texture, 32-bit float
    TC_TEXTURE_R16F = 8,     // 1 channel, 16-bit float
    TC_TEXTURE_R32F = 9,     // 1 channel, 32-bit float
} tc_texture_format;

// ============================================================================
// Storage kind & usage flags
// ============================================================================
//
// Most tc_texture instances are CPU-first: the source of truth lives in
// `tc_texture.data`, and bridge code uploads it to GPU on demand.
// Render targets break that model — the GPU image is the source of truth
// and is written into by render passes. Marking such a texture as
// GPU_FIRST tells the tgfx2 device path to allocate the image with the
// requested usage flags. CPU readback is not currently available through
// tc_texture_sync_to_cpu(); restore it through an IRenderDevice path.
typedef enum tc_texture_storage_kind {
    TC_TEXTURE_STORAGE_CPU_FIRST = 0, // source of truth is tex->data
    TC_TEXTURE_STORAGE_GPU_FIRST = 1, // source of truth is GPU image
} tc_texture_storage_kind;

// Usage hint that backends translate to native creation flags
// (VkImageUsageFlags on Vulkan; ignored on GL since the OpenGL upload
// path picks attachment / sampled state from the bind site). Bitfield —
// values OR together.
typedef enum tc_texture_usage_flags {
    TC_TEXTURE_USAGE_SAMPLED = 1u << 0,          // bound as a shader resource (default)
    TC_TEXTURE_USAGE_COLOR_ATTACHMENT = 1u << 1, // can be a color render target
    TC_TEXTURE_USAGE_DEPTH_ATTACHMENT = 1u << 2, // can be a depth/stencil render target
    TC_TEXTURE_USAGE_COPY_SRC = 1u << 3,         // valid source for blit / copy / readback
    TC_TEXTURE_USAGE_COPY_DST = 1u << 4,         // valid destination for blit / copy / upload
} tc_texture_usage_flags;

// Sampler state is independent of the image's storage and generated mip chain.
typedef enum tc_sampler_filter {
    TC_SAMPLER_FILTER_NEAREST = 0,
    TC_SAMPLER_FILTER_LINEAR = 1,
} tc_sampler_filter;

typedef enum tc_sampler_address {
    TC_SAMPLER_ADDRESS_REPEAT = 0,
    TC_SAMPLER_ADDRESS_MIRRORED_REPEAT = 1,
    TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE = 2,
    TC_SAMPLER_ADDRESS_CLAMP_TO_BORDER = 3,
} tc_sampler_address;

typedef enum tc_sampler_compare_op {
    TC_SAMPLER_COMPARE_NEVER = 0,
    TC_SAMPLER_COMPARE_LESS = 1,
    TC_SAMPLER_COMPARE_EQUAL = 2,
    TC_SAMPLER_COMPARE_LESS_EQUAL = 3,
    TC_SAMPLER_COMPARE_GREATER = 4,
    TC_SAMPLER_COMPARE_NOT_EQUAL = 5,
    TC_SAMPLER_COMPARE_GREATER_EQUAL = 6,
    TC_SAMPLER_COMPARE_ALWAYS = 7,
} tc_sampler_compare_op;

typedef struct tc_sampler_desc {
    uint8_t min_filter;     // tc_sampler_filter
    uint8_t mag_filter;     // tc_sampler_filter
    uint8_t mip_filter;     // tc_sampler_filter
    uint8_t address_u;      // tc_sampler_address
    uint8_t address_v;      // tc_sampler_address
    uint8_t address_w;      // tc_sampler_address
    uint8_t compare_enable; // boolean, 0 or 1
    uint8_t compare_op;     // tc_sampler_compare_op
    float max_anisotropy;
} tc_sampler_desc;

// Linear min/mag/mip, Repeat U/V/W, anisotropy 1, comparison disabled/Never.
TGFX_API tc_sampler_desc tc_sampler_desc_default(void);
// Portable descriptor validation. Device-specific limits are checked by the
// native backend. Invalid descriptors are logged and rejected unchanged.
TGFX_API bool tc_sampler_desc_validate(const tc_sampler_desc* sampler);

// ============================================================================
// Texture data
// ============================================================================

typedef struct tc_texture {
    // Immutable published view. Keep the read alive for every pointer access.
    const struct tc_resource_snapshot* _snapshot;
    uint32_t pool_index;
    uint32_t pool_generation;
    uint32_t revision; // Every publication, including sampler-only changes.
    uint32_t version;  // Image identity within this generation, shared by sampler revisions.
    char uuid[TC_UUID_SIZE];
    const char* name;
    const void* data; // CPU pixels, NULL for GPU-first attachments.
    uint32_t width;
    uint32_t height;
    uint8_t channels;        // 1, 2, 3, or 4
    uint8_t format;          // tc_texture_format
    uint8_t encoding;        // tc_texture_encoding
    uint8_t flip_x;          // transform flag
    uint8_t flip_y;          // transform flag (default true for OpenGL)
    uint8_t transpose;       // transform flag
    uint8_t mipmap;          // generate mipmaps on upload
    tc_sampler_desc sampler; // authoritative sampling state, independent of image version
    uint8_t storage_kind;    // tc_texture_storage_kind, default = CPU_FIRST
    uint32_t usage;          // tc_texture_usage_flags bitset, default = SAMPLED
    const char* source_path; // optional source file path owned by this version
} tc_texture;

// ============================================================================
// Helper functions
// ============================================================================

// Get bytes per pixel for format
TGFX_API size_t tc_texture_format_bpp(tc_texture_format format);

// Get channel count for format
TGFX_API uint8_t tc_texture_format_channels(tc_texture_format format);

// Tightly packed, single-layer base mip. Returns zero for invalid dimensions,
// unknown formats or a size that cannot be represented by pointer arithmetic.
TGFX_API size_t tc_texture_byte_size(uint32_t width, uint32_t height, tc_texture_format format);

// Sized CPU input for 8-bit textures. Every source must declare its actual
// buffer size; channels determine the stored format, without implicit padding.
typedef struct tc_texture_pixel_data {
    const void* data;
    size_t size_bytes;
    uint32_t width;
    uint32_t height;
    uint8_t channels;
} tc_texture_pixel_data;

TGFX_API bool tc_texture_validate_pixel_data(const tc_texture_pixel_data* pixels, tc_texture_format* out_format);

// Calculate the base-mip CPU payload size in bytes. tc_texture represents a
// single-layer 2D image; generated mip levels and GPU-only texture storage do
// not have a CPU payload here.
static inline size_t tc_texture_data_size(const tc_texture* tex) {
    if (!tex)
        return 0;
    return tc_texture_byte_size(tex->width, tex->height, (tc_texture_format)tex->format);
}

// ============================================================================
// Storage / usage accessors
// ============================================================================

static inline bool tc_texture_is_gpu_first(const tc_texture* tex) {
    return tex && tex->storage_kind == TC_TEXTURE_STORAGE_GPU_FIRST;
}

// GPU-first images do not expose mutable CPU storage. Read back through the device.
TGFX_API bool tc_texture_sync_to_cpu(const tc_texture* tex);

// ============================================================================
// UUID computation
// ============================================================================

// Compute UUID from texture data (FNV-1a hash)
TGFX_API void tc_texture_compute_uuid(const void* data,
                                      size_t size,
                                      uint32_t width,
                                      uint32_t height,
                                      uint8_t channels,
                                      tc_texture_encoding encoding,
                                      char* uuid_out);

#ifdef __cplusplus
}
#endif

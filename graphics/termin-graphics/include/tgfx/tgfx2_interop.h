// tgfx2_interop.h - C bridge to the active tgfx2 IRenderDevice.
#pragma once

#include "tgfx2/tgfx2_api.h"
#include <tcbase/tc_binding_types.h>

#ifdef __cplusplus
#include <cstdint>
namespace tgfx {
    class IRenderDevice;
}

extern "C" {
#else
#include <stdint.h>
#endif

// Install the one application-owned tgfx2 device used by C/Python interop.
// The owner token is opaque and must remain stable until release. Repeating
// the same device/owner claim is idempotent; every conflicting claim fails.
TGFX2_API int tgfx2_interop_claim_device(void* device, const void* owner);

// Release the installed device. Both device and owner must match the active
// claim; a non-owner cannot clear another application's graphics domain.
TGFX2_API int tgfx2_interop_release_device(void* device, const void* owner);

// Get the tgfx2 render device (returns NULL if not set).
TGFX2_API void* tgfx2_interop_get_device(void);
// Opaque identity of the current application graphics domain. Hosts use this
// for equality validation without receiving a callable device pointer.
TGFX2_API uintptr_t tgfx2_interop_get_graphics_domain_key(void);

// Registers a shader from the installed SDK builtin catalog for the current
// graphics domain. This is the backend-neutral host API for samples and
// embedders; it resolves the artifact matching the active backend.
TGFX2_API tc_shader_handle tgfx2_interop_register_builtin_shader(const char* shader_uuid);

// ---------------------------------------------------------------------------
// External GL texture registration - plain-C bridge to
// IRenderDevice::register_external_texture (OpenGL backend only).
//
// Intended for host code (C# / WPF through P/Invoke, any non-C++ caller)
// that already owns a GL texture (e.g. the color attachment of a WPF
// GLWpfControl framebuffer) and wants to hand it to the engine without
// talking to `IRenderDevice&` directly.
//
// `format` is a `tgfx::PixelFormat` cast to int. `usage` is a bitmask of
// `tgfx::TextureUsage` flags; the most common value is
// `Sampled | ColorAttachment | CopyDst` for a composite target.
//
// Returns a non-zero tgfx2 TextureHandle id on success. Returns 0 on error.
// The returned handle is owned by the caller; release it with
// `tgfx2_interop_destroy_texture_handle`.
TGFX2_API uint32_t tgfx2_interop_register_external_gl_texture(
    uint32_t gl_tex_id, uint32_t width, uint32_t height, int format, uint32_t usage);

// Release a handle previously returned by
// tgfx2_interop_register_external_gl_texture. Safe to call with id == 0.
TGFX2_API void tgfx2_interop_destroy_texture_handle(uint32_t handle_id);

// Copy/resolve one tgfx2 texture into another. Both arguments are
// TextureHandle ids owned by the current interop device.
TGFX2_API void tgfx2_interop_blit_texture(uint32_t src_handle_id, uint32_t dst_handle_id, int width, int height);

// ---------------------------------------------------------------------------
// D3D11 swapchain presentation bridge.
//
// WPF hosts that own an HWND can create a tgfx2-backed DXGI swapchain and
// present any texture produced by the current D3D11 tgfx2 device. The returned
// pointer is an opaque tgfx::D3D11Swapchain* configured for VSync and must be
// released with tgfx2_interop_destroy_d3d11_swapchain. The legacy
// sync_interval argument must therefore remain in the VSync range 1..4;
// passing 0 fails explicitly instead of emulating VSync-off without the
// required construction-time DXGI tearing flags. Functions return 1 on
// success and 0 on error; failures are logged through tc_log. The separate
// D3DImage bridge below is not a swapchain and is unaffected by this policy.
TGFX2_API void* tgfx2_interop_create_d3d11_swapchain(void* hwnd, uint32_t width, uint32_t height);

TGFX2_API void tgfx2_interop_destroy_d3d11_swapchain(void* swapchain);

TGFX2_API int tgfx2_interop_resize_d3d11_swapchain(void* swapchain, uint32_t width, uint32_t height);

TGFX2_API int tgfx2_interop_present_d3d11_swapchain(void* swapchain, uint32_t source_handle_id, uint32_t sync_interval);

// ---------------------------------------------------------------------------
// D3D11 -> WPF D3DImage presentation bridge.
//
// This path avoids creating a child-window DXGI swapchain. The bridge owns a
// shared BGRA texture visible to both the active tgfx2 D3D11 device and WPF's
// D3D9Ex-based D3DImage. C# obtains the IDirect3DSurface9 pointer through
// tgfx2_interop_get_d3d11_d3dimage_surface and passes it to
// D3DImage.SetBackBuffer. Each present blits the source tgfx2 texture into the
// shared texture; WPF composites it with the rest of the visual tree.
TGFX2_API void* tgfx2_interop_create_d3d11_d3dimage_bridge(uint32_t width, uint32_t height);

TGFX2_API void tgfx2_interop_destroy_d3d11_d3dimage_bridge(void* bridge);

TGFX2_API int tgfx2_interop_resize_d3d11_d3dimage_bridge(void* bridge, uint32_t width, uint32_t height);

TGFX2_API int tgfx2_interop_present_d3d11_d3dimage_bridge(void* bridge, uint32_t source_handle_id);

TGFX2_API void* tgfx2_interop_get_d3d11_d3dimage_surface(void* bridge);

// D3D11 shared frame for compositors that can import a DXGI NT handle.
typedef struct tgfx2_d3d11_shared_texture tgfx2_d3d11_shared_texture;

typedef struct tgfx2_d3d11_shared_texture_info {
    void* nt_handle;
    uint64_t adapter_luid;
    uint32_t width;
    uint32_t height;
    uint32_t dxgi_format; // DXGI_FORMAT_B8G8R8A8_UNORM (87), display sRGB bytes.
} tgfx2_d3d11_shared_texture_info;

typedef enum tgfx2_d3d11_shared_texture_result {
    TGFX2_D3D11_SHARED_TEXTURE_OK = 0,
    TGFX2_D3D11_SHARED_TEXTURE_INVALID_ARGUMENT = 1,
    TGFX2_D3D11_SHARED_TEXTURE_DEVICE_UNAVAILABLE = 2,
    TGFX2_D3D11_SHARED_TEXTURE_TIMEOUT = 3,
    TGFX2_D3D11_SHARED_TEXTURE_GPU_ERROR = 4,
} tgfx2_d3d11_shared_texture_result;

// Create and publish on the active D3D11 device's render thread. Serialize
// these calls with rendering and graphics device changes. The target owns
// its NT handle until destroy; duplicate it if an importer takes ownership.
// The consumer opens it on the adapter identified by adapter_luid. For a
// size change, create and import a new target and retire the old one after
// its consumer is done. Both outputs are cleared on failure.
TGFX2_API tgfx2_d3d11_shared_texture_result tgfx2_interop_create_d3d11_shared_texture(
    uint32_t width, uint32_t height, tgfx2_d3d11_shared_texture** texture, tgfx2_d3d11_shared_texture_info* info);

// Publish a color texture of the same size, owned by the active device that
// created the target. Termin acquires key 0 and releases key 1 after the GPU
// blit. On success the consumer acquires key 1 and releases key 0. A timeout
// leaves the pending frame intact. Use 0 to poll; UINT32_MAX is invalid.
// On GPU_ERROR, recreate the target before publishing again.
TGFX2_API tgfx2_d3d11_shared_texture_result tgfx2_interop_publish_d3d11_shared_texture(
    tgfx2_d3d11_shared_texture* texture, uint32_t source_handle_id, uint32_t timeout_ms);

// Release the target and close its NT handle. Safe with NULL and after the
// graphics device has been released. Calls using this target must have ended.
TGFX2_API void tgfx2_interop_destroy_d3d11_shared_texture(tgfx2_d3d11_shared_texture* texture);

#ifdef __cplusplus
}

// C++ typed accessors
namespace tgfx {

    inline bool claim_tgfx2_device(tgfx::IRenderDevice* device, const void* owner) {
        return tgfx2_interop_claim_device(static_cast<void*>(device), owner) != 0;
    }

    inline bool release_tgfx2_device(tgfx::IRenderDevice* device, const void* owner) {
        return tgfx2_interop_release_device(static_cast<void*>(device), owner) != 0;
    }

    inline tgfx::IRenderDevice* get_tgfx2_device() {
        return static_cast<tgfx::IRenderDevice*>(tgfx2_interop_get_device());
    }

} // namespace tgfx
#endif

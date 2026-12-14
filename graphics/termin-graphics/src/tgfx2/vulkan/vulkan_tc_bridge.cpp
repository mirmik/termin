#ifdef TGFX2_HAS_VULKAN

#include "tgfx2/pixel_format_utils.hpp"
#include "tgfx2/tc_texture_upload.hpp"
#include "tgfx2/vulkan/vulkan_render_device.hpp"

#include <span>

extern "C" {
#include <tcbase/tc_log.h>
#include <tgfx/resources/tc_texture.h>
#include <tgfx/resources/tc_texture_registry.h>
}

namespace tgfx {

    // --- tc_texture / tc_mesh per-device caches -----------------------------
    //
    // These replace the former file-scope g_tex_cache / g_mesh_cache singletons
    // in tgfx2_bridge.cpp. Bridge functions now delegate directly to
    // IRenderDevice on every backend.

    namespace {

        // Translate tc_texture_usage_flags bitset → tgfx::TextureUsage.
        TextureUsage tc_usage_to_tgfx(uint32_t usage) {
            uint32_t out = 0;
            if (usage & TC_TEXTURE_USAGE_SAMPLED)
                out |= static_cast<uint32_t>(TextureUsage::Sampled);
            if (usage & TC_TEXTURE_USAGE_COLOR_ATTACHMENT)
                out |= static_cast<uint32_t>(TextureUsage::ColorAttachment);
            if (usage & TC_TEXTURE_USAGE_DEPTH_ATTACHMENT)
                out |= static_cast<uint32_t>(TextureUsage::DepthStencilAttachment);
            if (usage & TC_TEXTURE_USAGE_COPY_SRC)
                out |= static_cast<uint32_t>(TextureUsage::CopySrc);
            if (usage & TC_TEXTURE_USAGE_COPY_DST)
                out |= static_cast<uint32_t>(TextureUsage::CopyDst);
            return static_cast<TextureUsage>(out);
        }

    } // anonymous namespace

    TextureHandle VulkanRenderDevice::ensure_tc_texture(tc_texture* tex) {
        if (!tex)
            return {};

        if (!tex->header.is_loaded) {
            const tc_texture_handle handle = tc_texture_find(tex->header.uuid);
            if (tc_texture_get(handle) != tex) {
                tc_log_error("VulkanRenderDevice::ensure_tc_texture: unloaded texture '%s' is not a registered resource",
                             tex->header.uuid);
                return {};
            }
            if (!tc_texture_ensure_loaded(handle))
                return {};
            tex = tc_texture_get(handle);
            if (!tex)
                return {};
        }

        const bool gpu_first = (tex->storage_kind == TC_TEXTURE_STORAGE_GPU_FIRST);

        if (tex->width == 0 || tex->height == 0) {
            tc_log(TC_LOG_ERROR,
                   "VulkanRenderDevice::ensure_tc_texture: tc_texture '%s' has zero size",
                   tex->header.name ? tex->header.name : tex->header.uuid);
            return {};
        }
        if (!gpu_first && !tex->data) {
            tc_log(TC_LOG_ERROR,
                   "VulkanRenderDevice::ensure_tc_texture: tc_texture '%s' has no CPU pixels",
                   tex->header.name ? tex->header.name : tex->header.uuid);
            return {};
        }

        tc_retirements_.observe(*this, *tex);
        const uint32_t pool_index = tex->header.pool_index;
        const uint32_t version = tex->header.version;

        std::lock_guard<std::mutex> lock(tc_texture_cache_mtx_);
        auto it = tc_texture_cache_.find(pool_index);
        if (it != tc_texture_cache_.end() && it->second.version == version) {
            return it->second.handle;
        }

        // Stale entry — destroy old handle before replacing it.
        if (it != tc_texture_cache_.end()) {
            if (it->second.handle)
                destroy(it->second.handle);
            tc_texture_cache_.erase(it);
        }

        TextureDesc desc;
        desc.width = tex->width;
        desc.height = tex->height;
        desc.mip_levels = 1;
        desc.sample_count = 1;

        if (gpu_first) {
            if (tex->mipmap) {
                tc_log(TC_LOG_ERROR,
                       "VulkanRenderDevice::ensure_tc_texture: GPU-first texture '%s' requests mipmaps without a "
                       "source chain",
                       tex->header.name ? tex->header.name : tex->header.uuid);
                return {};
            }
            // Render-target-style: no CPU upload, just allocate a blank
            // VkImage with whatever attachment bits the caller declared.
            // CopyDst is always added because the staging upload path uses
            // it and so do `blit_to_texture` / `clear_texture`.
            desc.format = pixel_format_for_tc_texture(static_cast<tc_texture_format>(tex->format),
                                                      static_cast<tc_texture_encoding>(tex->encoding));
            if (desc.format == PixelFormat::Undefined) {
                tc_log(TC_LOG_ERROR,
                       "VulkanRenderDevice::ensure_tc_texture: GPU-only tc_texture '%s' has unsupported format %u",
                       tex->header.name ? tex->header.name : tex->header.uuid,
                       static_cast<unsigned>(tex->format));
                return {};
            }
            desc.usage = tc_usage_to_tgfx(tex->usage) | TextureUsage::CopyDst;

            TextureHandle handle = create_texture(desc);
            if (!handle) {
                tc_log(TC_LOG_ERROR,
                       "VulkanRenderDevice::ensure_tc_texture: GPU-only create_texture failed for '%s'",
                       tex->header.name ? tex->header.name : tex->header.uuid);
                return {};
            }

            CachedTcTextureEntry entry;
            entry.handle = handle;
            entry.version = version;
            tc_texture_cache_.emplace(pool_index, entry);
            return handle;
        }

        TcTextureUpload upload;
        if (!prepare_tc_texture_upload(tex, upload))
            return {};

        desc.format = upload.format;
        desc.mip_levels = static_cast<uint32_t>(upload.levels.size());
        // CPU-first file textures are normally sampled by materials, but graph
        // pipelines may also route them through PresentToScreenPass/copy_texture
        // as a blit source. CopyDst is needed for staging upload; CopySrc is needed
        // for those texture-to-texture copies.
        desc.usage = TextureUsage::Sampled | TextureUsage::CopySrc | TextureUsage::CopyDst;

        TextureHandle handle = create_texture(desc);
        if (!handle) {
            tc_log(TC_LOG_ERROR,
                   "VulkanRenderDevice::ensure_tc_texture: create_texture failed for '%s'",
                   tex->header.name ? tex->header.name : tex->header.uuid);
            return {};
        }
        for (uint32_t mip = 0; mip < upload.levels.size(); ++mip) {
            const auto& pixels = upload.levels[mip];
            upload_texture(handle, std::span<const uint8_t>(pixels.data(), pixels.size()), mip);
        }

        CachedTcTextureEntry entry;
        entry.handle = handle;
        entry.version = version;
        tc_texture_cache_.emplace(pool_index, entry);
        return handle;
    }

    void VulkanRenderDevice::invalidate_tc_texture_cache(uint32_t pool_index) {
        std::lock_guard<std::mutex> lock(tc_texture_cache_mtx_);
        auto it = tc_texture_cache_.find(pool_index);
        if (it == tc_texture_cache_.end())
            return;
        if (it->second.handle)
            destroy(it->second.handle);
        tc_texture_cache_.erase(it);
    }

    std::pair<BufferHandle, BufferHandle> VulkanRenderDevice::ensure_tc_mesh(const tc_mesh* mesh) {
        return tc_mesh_cache_.ensure(*this, mesh);
    }

} // namespace tgfx

#endif // TGFX2_HAS_VULKAN

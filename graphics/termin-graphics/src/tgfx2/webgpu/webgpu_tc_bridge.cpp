#include "tgfx2/webgpu/webgpu_render_device.hpp"

#include "tgfx2/pixel_format_utils.hpp"
#include "tgfx2/tc_mesh_bridge.hpp"
#include "tgfx2/tc_texture_upload.hpp"

#include <span>

#include <tcbase/tc_log.hpp>

extern "C" {
#include "tgfx/resources/tc_texture.h"
#include "tgfx/resources/tc_texture_registry.h"
}

namespace tgfx {
    namespace {

        TextureUsage tc_usage_to_tgfx(uint32_t usage) {
            uint32_t result = 0;
            if (usage & TC_TEXTURE_USAGE_SAMPLED)
                result |= static_cast<uint32_t>(TextureUsage::Sampled);
            if (usage & TC_TEXTURE_USAGE_COLOR_ATTACHMENT)
                result |= static_cast<uint32_t>(TextureUsage::ColorAttachment);
            if (usage & TC_TEXTURE_USAGE_DEPTH_ATTACHMENT)
                result |= static_cast<uint32_t>(TextureUsage::DepthStencilAttachment);
            if (usage & TC_TEXTURE_USAGE_COPY_SRC)
                result |= static_cast<uint32_t>(TextureUsage::CopySrc);
            if (usage & TC_TEXTURE_USAGE_COPY_DST)
                result |= static_cast<uint32_t>(TextureUsage::CopyDst);
            return static_cast<TextureUsage>(result);
        }

    } // namespace

    TextureHandle WebGpuRenderDevice::ensure_tc_texture(tc_texture* texture) {
        if (!texture)
            return {};
        if (!texture->header.is_loaded) {
            const tc_texture_handle handle = tc_texture_find(texture->header.uuid);
            if (tc_texture_get(handle) != texture) {
                tc_log_error("WebGpuRenderDevice::ensure_tc_texture: unloaded texture '%s' is not a registered resource",
                             texture->header.uuid);
                return {};
            }
            if (!tc_texture_ensure_loaded(handle))
                return {};
            texture = tc_texture_get(handle);
            if (!texture)
                return {};
        }
        const bool gpu_first = texture->storage_kind == TC_TEXTURE_STORAGE_GPU_FIRST;
        if (texture->width == 0 || texture->height == 0 || (!gpu_first && !texture->data)) {
            tc::Log::error("WebGpuRenderDevice::ensure_tc_texture: texture '%s' has no image data",
                           texture->header.name ? texture->header.name : texture->header.uuid);
            return {};
        }
        tc_retirements_.observe(*this, *texture);
        auto cached = tc_texture_cache_.find(texture->header.pool_index);
        if (cached != tc_texture_cache_.end() && cached->second.version == texture->header.version) {
            return cached->second.handle;
        }
        if (cached != tc_texture_cache_.end()) {
            if (cached->second.handle)
                destroy(cached->second.handle);
            tc_texture_cache_.erase(cached);
        }

        TextureDesc desc;
        desc.width = texture->width;
        desc.height = texture->height;
        desc.sample_count = 1;
        if (gpu_first) {
            if (texture->mipmap) {
                tc::Log::error(
                    "WebGpuRenderDevice::ensure_tc_texture: GPU-first texture '%s' requests unsupported mip generation",
                    texture->header.name ? texture->header.name : texture->header.uuid);
                return {};
            }
            desc.format = pixel_format_for_tc_texture(static_cast<tc_texture_format>(texture->format),
                                                      static_cast<tc_texture_encoding>(texture->encoding));
            if (desc.format == PixelFormat::Undefined) {
                tc::Log::error("WebGpuRenderDevice::ensure_tc_texture: unsupported GPU texture format");
                return {};
            }
            desc.usage = tc_usage_to_tgfx(texture->usage) | TextureUsage::CopyDst;
            if (desc.usage == TextureUsage::CopyDst)
                desc.usage = desc.usage | TextureUsage::Sampled;
        } else {
            TcTextureUpload upload;
            if (!prepare_tc_texture_upload(texture, upload))
                return {};
            desc.format = upload.format;
            desc.mip_levels = static_cast<uint32_t>(upload.levels.size());
            desc.usage = TextureUsage::Sampled | TextureUsage::CopySrc | TextureUsage::CopyDst;
            TextureHandle handle = create_texture(desc);
            if (!handle)
                return {};
            for (uint32_t mip = 0; mip < upload.levels.size(); ++mip) {
                const auto& pixels = upload.levels[mip];
                upload_texture(handle, std::span<const uint8_t>(pixels.data(), pixels.size()), mip);
            }
            tc_texture_cache_.emplace(texture->header.pool_index,
                                      CachedTcTextureEntry{handle, texture->header.version});
            return handle;
        }

        TextureHandle handle = create_texture(desc);
        if (!handle)
            return {};
        tc_texture_cache_.emplace(texture->header.pool_index, CachedTcTextureEntry{handle, texture->header.version});
        return handle;
    }

    void WebGpuRenderDevice::invalidate_tc_texture_cache(uint32_t pool_index) {
        auto entry = tc_texture_cache_.find(pool_index);
        if (entry == tc_texture_cache_.end())
            return;
        if (entry->second.handle)
            destroy(entry->second.handle);
        tc_texture_cache_.erase(entry);
    }

    std::pair<BufferHandle, BufferHandle> WebGpuRenderDevice::ensure_tc_mesh(const tc_mesh* mesh) {
        return tc_mesh_cache_.ensure(*this, mesh);
    }

} // namespace tgfx

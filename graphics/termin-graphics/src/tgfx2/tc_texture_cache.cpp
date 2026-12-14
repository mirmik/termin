#include "tgfx2/tc_texture_cache.hpp"

#include "tgfx2/i_render_device.hpp"
#include "tgfx2/pixel_format_utils.hpp"
#include "tgfx2/tc_dependency_retirements.hpp"
#include "tgfx/resources/tc_texture_registry.h"

#include <map>
#include <mutex>
#include <tcbase/tc_log.h>
#include <tcbase/tc_resource_store.h>

namespace tgfx {
    namespace {
        TextureUsage target_usage(uint32_t usage) {
            // Clears and blits may write the target even without a CPU upload.
            TextureUsage result = TextureUsage::CopyDst;
            if (usage & TC_TEXTURE_USAGE_SAMPLED)
                result = result | TextureUsage::Sampled;
            if (usage & TC_TEXTURE_USAGE_COLOR_ATTACHMENT)
                result = result | TextureUsage::ColorAttachment;
            if (usage & TC_TEXTURE_USAGE_DEPTH_ATTACHMENT)
                result = result | TextureUsage::DepthStencilAttachment;
            if (usage & TC_TEXTURE_USAGE_COPY_SRC)
                result = result | TextureUsage::CopySrc;
            return result == TextureUsage::CopyDst ? result | TextureUsage::Sampled : result;
        }

        struct PendingImage {
            IRenderDevice& device;
            TextureHandle handle{};
            ~PendingImage() {
                if (handle)
                    device.destroy(handle);
            }
        };
    } // namespace

    struct TcTextureCache::Impl {
        std::mutex mutex;
        std::map<TcTextureKey, TextureHandle> entries;
    };

    TcTextureCache::TcTextureCache() : impl_(std::make_unique<Impl>()) {}
    TcTextureCache::~TcTextureCache() = default;

    TextureHandle TcTextureCache::ensure(IRenderDevice& device,
                                         TcDependencyRetirements& retirements,
                                         const tc_texture* source) {
        if (!source || tc_resource_snapshot_data(source->_snapshot) != source || !source->width || !source->height ||
            (!tc_texture_is_gpu_first(source) && !source->data)) {
            tc_log_error("TcTextureCache: expected a retained texture version with a complete image descriptor");
            return {};
        }
        const TcTextureKey key{source->pool_index, source->pool_generation, source->version};
        {
            std::lock_guard lock(impl_->mutex);
            auto it = impl_->entries.find(key);
            if (it != impl_->entries.end())
                return it->second;
        }

        // All device work, including failed or duplicate uploads, runs outside
        // the lock. A reentrant upload can finish first and win insertion.
        try {
            TextureDesc desc;
            desc.width = source->width;
            desc.height = source->height;
            desc.sample_count = 1;
            desc.mip_levels = 1;
            const tc_texture_upload* upload = nullptr;
            if (tc_texture_is_gpu_first(source)) {
                if (source->mipmap) {
                    tc_log_error("TcTextureCache: GPU-first image '%s' has no source mip chain", source->uuid);
                    return {};
                }
                desc.format = pixel_format_for_tc_texture(static_cast<tc_texture_format>(source->format),
                                                          static_cast<tc_texture_encoding>(source->encoding));
                if (desc.format == PixelFormat::Undefined) {
                    tc_log_error("TcTextureCache: unsupported format/encoding %u/%u for '%s'",
                                 unsigned(source->format), unsigned(source->encoding), source->uuid);
                    return {};
                }
                desc.usage = target_usage(source->usage);
            } else {
                upload = tc_texture_get_upload(source);
                if (!upload || !upload->count) {
                    tc_log_error("TcTextureCache: missing prepared image for '%s'", source->uuid);
                    return {};
                }
                desc.format = pixel_format_for_tc_texture(upload->format,
                                                          static_cast<tc_texture_encoding>(source->encoding));
                desc.mip_levels = upload->count;
                desc.usage = TextureUsage::Sampled | TextureUsage::CopySrc | TextureUsage::CopyDst;
            }

            PendingImage image{device, device.create_texture(desc)};
            if (!image.handle) {
                tc_log_error("TcTextureCache: failed to create image for '%s'", source->uuid);
                return {};
            }
            for (uint32_t mip = 0; upload && mip < upload->count; ++mip) {
                const auto& level = upload->levels[mip];
                device.upload_texture(image.handle, {level.data, level.size}, mip);
            }

            // The caller's read prevents retirement until observation and
            // publication have both finished. Samplers bind independently.
            retirements.observe(*source);
            std::lock_guard lock(impl_->mutex);
            auto [it, inserted] = impl_->entries.try_emplace(key, image.handle);
            if (inserted)
                image.handle = {};
            return it->second;
        } catch (const std::exception& e) {
            tc_log_error("TcTextureCache: upload failed for '%s': %s", source->uuid, e.what());
            return {};
        }
    }

    void TcTextureCache::invalidate(IRenderDevice& device, TcTextureKey key) {
        TextureHandle handle;
        {
            std::lock_guard lock(impl_->mutex);
            auto it = impl_->entries.find(key);
            if (it == impl_->entries.end())
                return;
            handle = it->second;
            impl_->entries.erase(it);
        }
        device.destroy(handle);
    }

    void TcTextureCache::clear(IRenderDevice& device) {
        decltype(impl_->entries) entries;
        {
            std::lock_guard lock(impl_->mutex);
            entries.swap(impl_->entries);
        }
        for (const auto& [key, handle] : entries)
            device.destroy(handle);
    }
} // namespace tgfx

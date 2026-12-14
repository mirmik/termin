#include "tgfx2/tc_texture_transfer.hpp"
#include "tgfx/tgfx_texture_handle.hpp"

#include "tgfx2/i_render_device.hpp"
#include "tgfx2/pixel_format_utils.hpp"
#include "tgfx2/tc_dependency_retirements.hpp"
#include "tgfx/resources/tc_texture_registry.h"

#include <algorithm>
#include <limits>
#include <map>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <tcbase/tc_log.h>
#include <tcbase/tc_resource_store.h>

namespace tgfx {
    TcTextureKey texture_image_key(const tc_texture& source) {
        return {source.pool_index, source.pool_generation, source.version};
    }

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

        bool valid_source(const tc_texture* source) {
            if (source && tc_resource_snapshot_data(source->_snapshot) == source && source->width && source->height &&
                (tc_texture_is_gpu_first(source) || source->data))
                return true;
            tc_log_error("TcTextureCache: expected a retained texture version with a complete image descriptor");
            return false;
        }

        struct ImagePlan {
            TextureDesc desc;
            const tc_texture_upload* upload = nullptr;
        };

        ImagePlan plan_image(const tc_texture& source) {
            ImagePlan plan;
            auto& desc = plan.desc;
            desc.width = source.width;
            desc.height = source.height;
            auto format = static_cast<tc_texture_format>(source.format);
            if (tc_texture_is_gpu_first(&source)) {
                if (source.mipmap)
                    throw std::runtime_error("GPU-first image has no source mip chain");
                desc.usage = target_usage(source.usage);
            } else {
                plan.upload = tc_texture_get_upload(&source);
                if (!plan.upload || !plan.upload->count || !plan.upload->levels)
                    throw std::runtime_error("missing prepared image");
                format = plan.upload->format;
                desc.mip_levels = plan.upload->count;
                desc.usage = TextureUsage::Sampled | TextureUsage::CopySrc | TextureUsage::CopyDst;
            }
            desc.format = pixel_format_for_tc_texture(format, static_cast<tc_texture_encoding>(source.encoding));
            if (desc.format == PixelFormat::Undefined)
                throw std::runtime_error("unsupported image format or encoding");
            return plan;
        }

        struct PendingImage {
            IRenderDevice& device;
            TextureHandle handle{};
            void discard() {
                if (handle)
                    device.destroy(std::exchange(handle, {}));
            }
            ~PendingImage() { discard(); }
        };
    } // namespace

    struct TcTextureCache::Impl {
        std::mutex mutex;
        std::map<TcTextureKey, TextureHandle> entries;

        TextureHandle find(const tc_texture& source) {
            std::lock_guard lock(mutex);
            auto it = entries.find(texture_image_key(source));
            return it == entries.end() ? TextureHandle{} : it->second;
        }

        TextureHandle publish(TcDependencyRetirements& retirements, const tc_texture& source, TextureHandle& image) {
            // The retained read excludes retirement through observation and insertion.
            // Device calls (including destruction of a losing upload) stay outside the lock.
            retirements.observe(source);
            std::lock_guard lock(mutex);
            auto [it, inserted] = entries.try_emplace(texture_image_key(source), image);
            if (inserted)
                image = {};
            return it->second;
        }
    };

    TcTextureCache::TcTextureCache() : impl_(std::make_unique<Impl>()) {}
    TcTextureCache::~TcTextureCache() = default;

    TextureHandle TcTextureCache::ensure(IRenderDevice& device,
                                         TcDependencyRetirements& retirements,
                                         const tc_texture* source) {
        if (!valid_source(source))
            return {};
        if (auto cached = impl_->find(*source))
            return cached;
        try {
            const auto plan = plan_image(*source);
            PendingImage image{device, device.create_texture(plan.desc)};
            if (!image.handle)
                throw std::runtime_error("image allocation failed");
            for (uint32_t mip = 0; plan.upload && mip < plan.upload->count; ++mip) {
                const auto& level = plan.upload->levels[mip];
                device.upload_texture(image.handle, {level.data, level.size}, mip);
            }
            return impl_->publish(retirements, *source, image.handle);
        } catch (const std::exception& e) {
            tc_log_error("TcTextureCache: upload failed for '%s': %s", source->uuid, e.what());
            return {};
        }
    }

    struct TcTextureTransfer::State {
        TcTextureCache& cache;
        std::weak_ptr<const void> lifetime;
        termin::TcTextureRead source;
        IRenderDevice& device;
        TextureHandle image{};
        const tc_texture_upload* upload = nullptr;
        size_t pixel_bytes = 0;
        uint32_t mip = 0, row = 0;
        size_t outstanding = 0;
        bool failed = false;

        State(TcTextureCache& owner, IRenderDevice& device, const tc_texture* version)
            : cache(owner), lifetime(device.lifetime_token()), source(termin::TcTextureRead::retain(version)),
              device(device) {
            if (!source)
                throw std::runtime_error("cannot retain texture version");
        }

        void discard() {
            if (image && !lifetime.expired())
                device.discard_upload_image(std::exchange(image, {}));
        }
        ~State() { discard(); }
    };

    TcTextureTransferStatus TcTextureTransfer::status() const {
        if (!state_ || state_->failed || state_->lifetime.expired())
            return TcTextureTransferStatus::Failed;
        if (state_->upload && state_->mip < state_->upload->count)
            return TcTextureTransferStatus::Recording;
        return state_->outstanding ? TcTextureTransferStatus::Waiting : TcTextureTransferStatus::Complete;
    }

    TcTextureTransfer TcTextureCache::begin_upload(IRenderDevice& device, const tc_texture* source) {
        if (!valid_source(source))
            return {};
        try {
            if (tc_texture_is_gpu_first(source))
                throw std::runtime_error("expected a CPU image");
            TcTextureTransfer transfer;
            transfer.state_ = std::make_shared<TcTextureTransfer::State>(*this, device, source);
            if (impl_->find(*source))
                return transfer;
            const auto plan = plan_image(*source);
            auto& state = *transfer.state_;
            state.upload = plan.upload;
            state.pixel_bytes = pixel_format_byte_size(plan.desc.format);
            if (!state.pixel_bytes || is_depth_format(plan.desc.format))
                throw std::runtime_error("expected an uncompressed color image");
            state.image = device.create_upload_image(plan.desc);
            if (!state.image)
                throw std::runtime_error("image allocation failed");
            return transfer;
        } catch (const std::exception& e) {
            tc_log_error("TcTextureCache: cannot begin upload for '%s': %s", source->uuid, e.what());
            return {};
        }
    }

    TextureHandle TcTextureCache::publish(TcDependencyRetirements& retirements, TcTextureTransfer& transfer) {
        if (transfer.status() != TcTextureTransferStatus::Complete || &transfer.state_->cache != this) {
            tc_log_error("TcTextureCache: cannot publish an incomplete or foreign transfer");
            return {};
        }
        auto& state = *transfer.state_;
        const auto& source = *state.source.get();
        try {
            if (!state.image) {
                if (auto cached = impl_->find(source))
                    return cached;
                throw std::runtime_error("cached image was invalidated");
            }
            auto result = impl_->publish(retirements, source, state.image);
            state.discard(); // A synchronous ensure may have won the race.
            return result;
        } catch (const std::exception& e) {
            state.failed = true;
            tc_log_error("TcTextureCache: cannot publish '%s': %s", source.uuid, e.what());
            return {};
        }
    }

    TcTextureUploadBatch::TcTextureUploadBatch(IRenderDevice& device, size_t capacity, size_t alignment,
                                               size_t max_strip_bytes)
        : device_(device), capacity_(capacity), alignment_(alignment), max_strip_bytes_(max_strip_bytes) {
        if (!capacity || !alignment || !max_strip_bytes) {
            tc_log_error("TcTextureUploadBatch: limits and alignment must be positive");
            throw std::invalid_argument("TcTextureUploadBatch: limits and alignment must be positive");
        }
    }

    TcTextureUploadBatch::~TcTextureUploadBatch() {
        if (!entries_.empty())
            finish(false);
    }

    TcTextureUploadBatch::Result TcTextureUploadBatch::append(TcTextureTransfer& transfer) {
        if (transfer.status() != TcTextureTransferStatus::Recording || &transfer.state_->device != &device_) {
            tc_log_error("TcTextureUploadBatch: expected a recording transfer from this device");
            return Result::Failed;
        }
        auto& state = *transfer.state_;
        const auto& source = *state.source.get();
        const auto fail = [&](const char* reason) {
            state.failed = true;
            tc_log_error("TcTextureUploadBatch: '%s' mip %u: %s", source.uuid, state.mip, reason);
            return Result::Failed;
        };
        const auto& level = state.upload->levels[state.mip];
        const uint32_t width = std::max(1u, source.width >> state.mip);
        const uint32_t height = std::max(1u, source.height >> state.mip);
        if (width > std::numeric_limits<size_t>::max() / state.pixel_bytes)
            return fail("row size overflow");
        const size_t stride = size_t(width) * state.pixel_bytes;
        if (!level.data || !stride || level.size / height != stride || level.size % height)
            return fail("invalid level size");
        if (stride > std::min(capacity_, max_strip_bytes_))
            return fail("one row exceeds the upload limit");

        // Offsets satisfy both staging and texel block alignment. Compute the
        // remaining space by subtraction, without rounding past SIZE_MAX.
        const size_t factor = state.pixel_bytes / std::gcd(alignment_, state.pixel_bytes);
        if (alignment_ > std::numeric_limits<size_t>::max() / factor)
            return fail("offset alignment overflow");
        const size_t alignment = alignment_ * factor;
        const size_t padding = (alignment - used_ % alignment) % alignment;
        if (padding > capacity_ - used_)
            return Result::Full;
        const size_t offset = used_ + padding;
        const auto rows = static_cast<uint32_t>(std::min<size_t>(
            height - state.row, std::min(capacity_ - offset, max_strip_bytes_) / stride));
        if (!rows)
            return Result::Full;
        TcTextureCopy copy{state.image, state.mip, state.row, width, rows, offset,
                           {level.data + stride * state.row, stride * rows}};
        entries_.push_back({transfer.state_, copy});
        ++state.outstanding;
        used_ = offset + copy.bytes.size();
        state.row += rows;
        if (state.row == height) {
            state.row = 0;
            ++state.mip;
        }
        return Result::Recorded;
    }

    void TcTextureUploadBatch::finish(bool success) {
        for (auto& entry : entries_) {
            if (!success && !entry.state->failed) {
                entry.state->failed = true;
                tc_log_error("TcTextureUploadBatch: discarded upload for '%s'", entry.state->source->uuid);
            }
            --entry.state->outstanding;
        }
        entries_.clear();
        used_ = 0;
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

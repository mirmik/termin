#pragma once

#include "tgfx2/tc_texture_cache.hpp"

#include <cstddef>
#include <span>
#include <vector>

namespace tgfx {
    enum class TcTextureTransferStatus { Recording, Waiting, Complete, Failed };

    // Single owner, serialized with device operations. A cache hit is immediately
    // Complete. Destroy/reset the transfer to cancel without publishing. Batches
    // keep the private image alive until their last use on the device.
    class TGFX2_API TcTextureTransfer {
    public:
        TcTextureTransfer() = default;
        TcTextureTransfer(TcTextureTransfer&&) noexcept = default;
        TcTextureTransfer& operator=(TcTextureTransfer&&) noexcept = default;
        TcTextureTransferStatus status() const;

    private:
        friend class TcTextureCache;
        friend class TcTextureUploadBatch;
        struct State;
        std::shared_ptr<State> state_;
    };

    struct TcTextureCopy {
        TextureHandle destination;
        uint32_t mip, row, width, height;
        size_t offset; // Byte offset in this batch's staging area.
        std::span<const uint8_t> bytes; // Borrowed until the batch finishes.
    };

    // Backend-owned. Append one full-width strip at a time, then submit the
    // copies in order. Keep the batch until completion, including on cancellation.
    // A discarded, unsubmitted batch fails every transfer it references.
    class TGFX2_API TcTextureUploadBatch {
    public:
        enum class Result { Recorded, Full, Failed };
        TcTextureUploadBatch(IRenderDevice& device, size_t capacity, size_t alignment,
                             size_t max_strip_bytes = 2 * 1024 * 1024);
        ~TcTextureUploadBatch();
        TcTextureUploadBatch(const TcTextureUploadBatch&) = delete;
        TcTextureUploadBatch& operator=(const TcTextureUploadBatch&) = delete;

        [[nodiscard]] Result append(TcTextureTransfer& transfer);
        size_t size_bytes() const { return used_; }
        size_t count() const { return entries_.size(); }
        TcTextureCopy copy(size_t index) const { return entries_.at(index).copy; }
        void finish(bool success);

    private:
        struct Entry {
            std::shared_ptr<TcTextureTransfer::State> state;
            TcTextureCopy copy;
        };
        IRenderDevice& device_;
        size_t capacity_, alignment_, max_strip_bytes_;
        size_t used_ = 0;
        std::vector<Entry> entries_;
    };
} // namespace tgfx

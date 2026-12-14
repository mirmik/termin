#pragma once

#include "tgfx2/tc_texture_cache.hpp"

#include <chrono>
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

    struct TcTextureUploadStats {
        size_t in_flight = 0;
        uint64_t submissions = 0;
        uint64_t copies = 0;
        uint64_t copied_bytes = 0;
        uint64_t staging_capacity = 0;
        uint64_t staging_allocation_bytes = 0;
        uint64_t destination_allocation_bytes = 0; // Cumulative, including cancelled images.
    };

    // Optional, owned by the device. All calls are serialized on its owner.
    // Poll even after cancellation to release submitted work without a frame.
    class TGFX2_TYPE_API ITcTextureUploadQueue {
    public:
        enum class Result { Submitted, Busy, Idle, Failed };
        using Clock = std::chrono::steady_clock;
        virtual ~ITcTextureUploadQueue() = default;
        [[nodiscard]] virtual TcTextureTransfer begin(const tc_texture* source) = 0;
        // Submit at most one batch, skipping complete and waiting transfers.
        // Busy means both slots are occupied. Idle means no work fit the step.
        // Terminal device errors throw as they do on frame submission.
        [[nodiscard]] virtual Result submit(std::span<TcTextureTransfer> transfers, size_t max_copies = 32,
                                             Clock::time_point deadline = Clock::time_point::max()) = 0;
        virtual void poll() = 0;
        [[nodiscard]] virtual TextureHandle publish(TcTextureTransfer& transfer) = 0;
        virtual TcTextureUploadStats stats() const = 0;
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

#pragma once

#include "tgfx2/tc_mesh_buffer_cache.hpp"

#include <span>
#include <vector>

namespace tgfx {
    enum class TcMeshTransferStatus {
        Recording,
        Waiting,
        Complete,
        Failed
    };

    // Serialized on the device owner. A hit is immediately Complete. Reset to
    // cancel. Outstanding batches retain the read and both private buffers.
    class TGFX2_API TcMeshTransfer {
    public:
        TcMeshTransfer() = default;
        TcMeshTransfer(TcMeshTransfer&&) noexcept = default;
        TcMeshTransfer& operator=(TcMeshTransfer&&) noexcept = default;
        TcMeshTransferStatus status() const;

    private:
        friend class TcMeshBufferCache;
        friend class TcMeshUploadBatch;
        struct State;
        std::shared_ptr<State> state_;
    };

    struct TcMeshBufferCopy {
        BufferHandle destination;
        size_t destination_offset;
        size_t offset;                  // Byte offset in this batch's staging area.
        std::span<const uint8_t> bytes; // Borrowed until finish().
    };

    // Append one range at a time, never crossing from vertices to indices.
    // Keep each submitted batch until the device signals its completion.
    // Dropping an unsubmitted batch fails all its transfers.
    class TGFX2_API TcMeshUploadBatch {
    public:
        enum class Result {
            Recorded,
            Full,
            Failed
        };
        TcMeshUploadBatch(IRenderDevice& device, size_t capacity, size_t max_copy_bytes = 2 * 1024 * 1024);
        ~TcMeshUploadBatch();
        TcMeshUploadBatch(const TcMeshUploadBatch&) = delete;
        TcMeshUploadBatch& operator=(const TcMeshUploadBatch&) = delete;

        // A shared staging slot may already contain a prefix of texture data.
        // Offsets and size_bytes() are relative to the start of the whole slot.
        [[nodiscard]] Result append(TcMeshTransfer& transfer, size_t staging_prefix = 0);
        size_t size_bytes() const {
            return used_;
        }
        size_t count() const {
            return entries_.size();
        }
        TcMeshBufferCopy copy(size_t index) const {
            return entries_.at(index).copy;
        }
        void finish(bool success);

    private:
        struct Entry {
            std::shared_ptr<TcMeshTransfer::State> state;
            TcMeshBufferCopy copy;
        };
        IRenderDevice& device_;
        size_t capacity_, max_copy_bytes_;
        size_t used_ = 0;
        std::vector<Entry> entries_;
    };
} // namespace tgfx

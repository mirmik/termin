#pragma once

#include "tgfx2/tc_mesh_transfer.hpp"
#include "tgfx2/tc_texture_transfer.hpp"

#include <chrono>

namespace tgfx {
    struct TcUploadStats {
        size_t in_flight = 0;
        uint64_t submissions = 0;
        uint64_t copies = 0; // Combined strip and buffer range count.
        uint64_t texture_bytes = 0;
        uint64_t mesh_bytes = 0;
        uint64_t staging_capacity = 0;
        uint64_t staging_allocation_bytes = 0;
        // Cumulative destination allocations, including cancelled transfers.
        uint64_t texture_allocation_bytes = 0;
        uint64_t mesh_allocation_bytes = 0;
        // A native allocation can still be running before the first GPU submission.
        bool allocating = false;
    };

    // Optional, owned by the device. All calls are serialized on its owner.
    // Poll even after cancellation to release submitted work without a frame.
    class TGFX2_TYPE_API ITcUploadQueue {
    public:
        enum class Result {
            Submitted,
            Busy,
            Idle,
            Failed
        };
        using Clock = std::chrono::steady_clock;
        ITcUploadQueue();
        virtual ~ITcUploadQueue();
        [[nodiscard]] virtual TcTextureTransfer begin(const tc_texture* source) = 0;
        [[nodiscard]] virtual TcMeshTransfer begin(const tc_mesh* source) = 0;
        // Submit at most one packet. Both kinds share its space, copy limit
        // and deadline. Complete and waiting transfers consume no budget.
        // Busy means both slots are occupied. Idle means no packet was
        // recorded, including while a private allocation is in progress.
        // Terminal device errors throw as they do on frame submission.
        [[nodiscard]] virtual Result submit(std::span<TcTextureTransfer> textures,
                                            std::span<TcMeshTransfer> meshes = {},
                                            size_t max_copies = 32,
                                            Clock::time_point deadline = Clock::time_point::max()) = 0;
        virtual void poll() = 0;
        [[nodiscard]] virtual TextureHandle publish(TcTextureTransfer& transfer) = 0;
        [[nodiscard]] virtual TcMeshBufferCache::Buffers publish(TcMeshTransfer& transfer) = 0;
        virtual TcUploadStats stats() const = 0;
    };
} // namespace tgfx

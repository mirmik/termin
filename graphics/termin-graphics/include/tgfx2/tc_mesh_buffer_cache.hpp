#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

#include "tgfx2/handles.hpp"
#include "tgfx2/tgfx2_api.h"

struct tc_mesh;

namespace tgfx {

    class IRenderDevice;
    class TcMeshTransfer;

    struct TcMeshBufferKey {
        uint32_t index = 0;
        uint32_t generation = 0;
        uint32_t version = 0; // Buffer version, independent of draw and section edits.

        auto operator<=>(const TcMeshBufferKey&) const = default;
    };

    struct TcMeshBufferInfo {
        TcMeshBufferKey key;
        size_t vertex_bytes = 0;
        size_t index_bytes = 0;

        explicit operator bool() const {
            return key.version != 0;
        }
        size_t size_bytes() const {
            return vertex_bytes + index_bytes;
        }
    };

    // Empty for unpublished, non-indexed or unrepresentable geometry.
    TGFX2_API TcMeshBufferInfo describe_mesh_buffers(const tc_mesh* mesh);

    // One instance per device. The device serializes all cache operations with
    // other graphics work. Only the retirement hook may run concurrently.
    class TGFX2_API TcMeshBufferCache {
    public:
        TcMeshBufferCache();
        ~TcMeshBufferCache();

        // The caller pins a published geometry version through command recording.
        // Handles are borrowed. Multiple versions can coexist on the same device.
        using Buffers = std::pair<BufferHandle, BufferHandle>;
        Buffers ensure(IRenderDevice& device, const tc_mesh* mesh);

        // See tc_mesh_transfer.hpp. Only publish after every copy has completed.
        [[nodiscard]] TcMeshTransfer begin_upload(IRenderDevice& device, const tc_mesh* mesh);
        [[nodiscard]] Buffers publish(TcMeshTransfer& transfer);

        // Submit consumes retirements on the device's executor. Backends retain
        // their usual in-flight destruction rules, including Vulkan frame fences.
        void collect(IRenderDevice& device);

        // Called during device teardown. Backends that release their entire
        // buffer pool directly may simply let the cache object expire.
        void clear(IRenderDevice& device);

    private:
        friend class TcMeshTransfer;
        struct PendingBuffers;
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace tgfx

#pragma once

#include <memory>
#include <utility>

#include "tgfx2/handles.hpp"
#include "tgfx2/tgfx2_api.h"

struct tc_mesh;

namespace tgfx {

    class IRenderDevice;

    // One instance per device. The device serializes ensure/collect/clear with
    // other graphics work. Only the retirement hook may run concurrently.
    class TGFX2_API TcMeshBufferCache {
    public:
        TcMeshBufferCache();
        ~TcMeshBufferCache();

        // The caller pins a published geometry version through command recording.
        // Handles are borrowed. Multiple versions can coexist on the same device.
        std::pair<BufferHandle, BufferHandle> ensure(IRenderDevice& device, const tc_mesh* mesh);

        // Submit consumes retirements on the device's executor. Backends retain
        // their usual in-flight destruction rules, including Vulkan frame fences.
        void collect(IRenderDevice& device);

        // Called during device teardown. Backends that release their entire
        // buffer pool directly may simply let the cache object expire.
        void clear(IRenderDevice& device);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace tgfx

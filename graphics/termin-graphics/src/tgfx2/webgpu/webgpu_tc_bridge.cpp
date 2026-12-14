#include "tgfx2/webgpu/webgpu_render_device.hpp"

namespace tgfx {

    std::pair<BufferHandle, BufferHandle> WebGpuRenderDevice::ensure_tc_mesh(const tc_mesh* mesh) {
        return tc_mesh_cache_.ensure(*this, mesh);
    }

} // namespace tgfx

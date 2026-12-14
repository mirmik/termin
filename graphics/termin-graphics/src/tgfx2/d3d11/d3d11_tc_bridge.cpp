#include "tgfx2/d3d11/d3d11_render_device.hpp"

namespace tgfx {

    std::pair<BufferHandle, BufferHandle> D3D11RenderDevice::ensure_tc_mesh(const tc_mesh* mesh) {
        return tc_mesh_cache_.ensure(*this, mesh);
    }

} // namespace tgfx

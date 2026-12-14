#ifdef TGFX2_HAS_VULKAN

#include "tgfx2/vulkan/vulkan_render_device.hpp"

namespace tgfx {

    std::pair<BufferHandle, BufferHandle> VulkanRenderDevice::ensure_tc_mesh(const tc_mesh* mesh) {
        return tc_mesh_cache_.ensure(*this, mesh);
    }

} // namespace tgfx

#endif // TGFX2_HAS_VULKAN

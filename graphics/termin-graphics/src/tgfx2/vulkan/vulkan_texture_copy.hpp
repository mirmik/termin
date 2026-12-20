#pragma once

#include "tgfx2/vulkan/vulkan_render_device.hpp"

namespace tgfx::vulkan_detail {
    bool prepare_texture_copy(const VkTextureResource& image, uint32_t mip, uint32_t x, uint32_t y,
                              uint32_t width, uint32_t height, size_t offset, size_t bytes,
                              VkBufferImageCopy& region);

    void record_texture_copies(VulkanRenderDevice& device, VkCommandBuffer cmd, VkBuffer staging,
                               VkTextureResource& image, std::span<const VkBufferImageCopy> regions);
} // namespace tgfx::vulkan_detail

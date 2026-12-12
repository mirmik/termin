#pragma once

#include "tgfx2/descriptors.hpp"
#include <vulkan/vulkan.h>

namespace tgfx::vulkan_detail {

    inline constexpr VkPipelineStageFlags image_shader_stages() {
        // Covers every shader stage supported by the queue, without requesting
        // optional tessellation/geometry/compute stage bits on unsupported queues.
        return VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    }

    inline bool image_needs_view(TextureUsage usage) {
        return has_flag(usage, TextureUsage::Sampled | TextureUsage::Storage |
                               TextureUsage::ColorAttachment | TextureUsage::DepthStencilAttachment);
    }

    inline VkImageLayout image_after_transfer_layout(const TextureDesc& desc, VkImageLayout previous) {
        // Sampled descriptors require this layout before entering a render pass.
        // For other usages preserve the previous state, or initialize a legal
        // state when this is the destination's first write.
        if (has_flag(desc.usage, TextureUsage::Sampled))
            return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (previous != VK_IMAGE_LAYOUT_UNDEFINED && previous != VK_IMAGE_LAYOUT_PREINITIALIZED)
            return previous;
        if (has_flag(desc.usage, TextureUsage::Storage))
            return VK_IMAGE_LAYOUT_GENERAL;
        if (has_flag(desc.usage, TextureUsage::ColorAttachment))
            return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        if (has_flag(desc.usage, TextureUsage::DepthStencilAttachment))
            return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    }

    // A depth/stencil attachment may perform reads and writes in either fragment
    // test stage. Restricting a layout transition to only one of them leaves the
    // other stage outside the dependency scope and can expose stale depth data to
    // a following shader read on stricter drivers.
    inline constexpr VkPipelineStageFlags depth_stencil_attachment_stages() {
        return VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    }

    inline constexpr VkAccessFlags color_attachment_accesses() {
        return VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    }

    inline constexpr VkAccessFlags depth_stencil_attachment_accesses() {
        return VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    }

    // The subpass and every barrier recorded inside it must agree on
    // dependency flags. A multiview pass orders each view independently.
    inline constexpr VkSubpassDependency framebuffer_local_dependency(uint32_t view_mask) {
        VkSubpassDependency dep{};
        dep.srcSubpass = dep.dstSubpass = 0;
        dep.srcStageMask = dep.dstStageMask =
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | depth_stencil_attachment_stages();
        dep.srcAccessMask = dep.dstAccessMask = color_attachment_accesses() | depth_stencil_attachment_accesses();
        dep.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
        if (view_mask != 0)
            dep.dependencyFlags |= VK_DEPENDENCY_VIEW_LOCAL_BIT;
        return dep;
    }

} // namespace tgfx::vulkan_detail

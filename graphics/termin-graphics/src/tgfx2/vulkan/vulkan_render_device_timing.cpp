#include "tgfx2/vulkan/vulkan_render_device.hpp"
#include "tgfx2/vulkan/internal/gpu_timestamp_math.hpp"

#include <array>
#include <cstdint>

#include <tcbase/tc_log.h>

namespace tgfx {

    void VulkanRenderDevice::create_gpu_timestamp_pools() {
        if (!caps_.supports_timestamp_queries) {
            return;
        }

        VkQueryPoolCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        ci.queryType = VK_QUERY_TYPE_TIMESTAMP;
        ci.queryCount = 2;
        for (uint32_t i = 0; i < kFrameSlotCount; ++i) {
            const VkResult result = vkCreateQueryPool(device_, &ci, nullptr, &gpu_timestamp_pools_[i]);
            if (result == VK_SUCCESS) {
                continue;
            }
            tc_log(TC_LOG_ERROR,
                   "[tgfx2/vulkan] Failed to create GPU timestamp query pool for slot %u: VkResult=%d",
                   i,
                   static_cast<int>(result));
            for (VkQueryPool& pool : gpu_timestamp_pools_) {
                if (pool != VK_NULL_HANDLE) {
                    vkDestroyQueryPool(device_, pool, nullptr);
                    pool = VK_NULL_HANDLE;
                }
            }
            caps_.supports_timestamp_queries = false;
            return;
        }

        std::array<VkCommandBuffer, kFrameSlotCount * 2> command_buffers{};
        VkCommandBufferAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool = command_pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = static_cast<uint32_t>(command_buffers.size());
        const VkResult allocate_result = vkAllocateCommandBuffers(device_, &ai, command_buffers.data());
        if (allocate_result != VK_SUCCESS) {
            tc_log(TC_LOG_ERROR,
                   "[tgfx2/vulkan] Failed to allocate GPU timestamp command buffers: VkResult=%d",
                   static_cast<int>(allocate_result));
            for (VkQueryPool& pool : gpu_timestamp_pools_) {
                vkDestroyQueryPool(device_, pool, nullptr);
                pool = VK_NULL_HANDLE;
            }
            caps_.supports_timestamp_queries = false;
            return;
        }
        for (uint32_t i = 0; i < kFrameSlotCount; ++i) {
            gpu_timestamp_begin_cbs_[i] = command_buffers[i * 2];
            gpu_timestamp_end_cbs_[i] = command_buffers[i * 2 + 1];
        }
    }

    bool VulkanRenderDevice::record_gpu_timestamp_commands(uint32_t slot) {
        if (!caps_.supports_timestamp_queries || slot >= kFrameSlotCount) {
            return false;
        }
        const VkQueryPool pool = gpu_timestamp_pools_[slot];
        const VkCommandBuffer begin_cb = gpu_timestamp_begin_cbs_[slot];
        const VkCommandBuffer end_cb = gpu_timestamp_end_cbs_[slot];
        if (pool == VK_NULL_HANDLE || begin_cb == VK_NULL_HANDLE || end_cb == VK_NULL_HANDLE) {
            tc_log(TC_LOG_ERROR, "[tgfx2/vulkan] Incomplete GPU timestamp resources for frame slot %u", slot);
            return false;
        }

        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkResetCommandBuffer(begin_cb, 0);
        if (vkBeginCommandBuffer(begin_cb, &bi) != VK_SUCCESS) {
            tc_log(TC_LOG_ERROR, "[tgfx2/vulkan] Failed to begin GPU timestamp prefix command buffer");
            return false;
        }
        vkCmdResetQueryPool(begin_cb, pool, 0, 2);
        vkCmdWriteTimestamp(begin_cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, pool, 0);
        if (vkEndCommandBuffer(begin_cb) != VK_SUCCESS) {
            tc_log(TC_LOG_ERROR, "[tgfx2/vulkan] Failed to end GPU timestamp prefix command buffer");
            return false;
        }

        vkResetCommandBuffer(end_cb, 0);
        if (vkBeginCommandBuffer(end_cb, &bi) != VK_SUCCESS) {
            tc_log(TC_LOG_ERROR, "[tgfx2/vulkan] Failed to begin GPU timestamp suffix command buffer");
            return false;
        }
        VkMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        // Execution dependency only: the suffix timestamp must not pass any
        // command from the upload/render command buffers submitted before it.
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = 0;
        vkCmdPipelineBarrier(end_cb,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0,
                             1,
                             &barrier,
                             0,
                             nullptr,
                             0,
                             nullptr);
        vkCmdWriteTimestamp(end_cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, 1);
        if (vkEndCommandBuffer(end_cb) != VK_SUCCESS) {
            tc_log(TC_LOG_ERROR, "[tgfx2/vulkan] Failed to end GPU timestamp suffix command buffer");
            return false;
        }
        return true;
    }

    void VulkanRenderDevice::complete_gpu_frame_timing(uint32_t slot) {
        const std::int64_t frame_number = gpu_timestamp_frames_[slot];
        if (frame_number < 0) {
            return;
        }
        gpu_timestamp_frames_[slot] = -1;

        std::array<std::uint64_t, 4> values{};
        const VkResult result = vkGetQueryPoolResults(device_,
                                                      gpu_timestamp_pools_[slot],
                                                      0,
                                                      2,
                                                      sizeof(values),
                                                      values.data(),
                                                      sizeof(std::uint64_t) * 2,
                                                      VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (result != VK_SUCCESS) {
            tc_log(TC_LOG_ERROR,
                   "[tgfx2/vulkan] Failed to read completed GPU timestamps for frame %lld: VkResult=%d",
                   static_cast<long long>(frame_number),
                   static_cast<int>(result));
            return;
        }
        if (values[1] == 0 || values[3] == 0) {
            tc_log(TC_LOG_ERROR,
                   "[tgfx2/vulkan] GPU timestamps unavailable after fence completion for frame %lld",
                   static_cast<long long>(frame_number));
            return;
        }

        double duration_ms = 0.0;
        if (!vulkan_detail::gpu_timestamp_duration_ms(
                values[0], values[2], gpu_timestamp_valid_bits_, gpu_timestamp_period_ns_, duration_ms)) {
            tc_log(TC_LOG_ERROR,
                   "[tgfx2/vulkan] Invalid GPU timestamp duration for frame %lld",
                   static_cast<long long>(frame_number));
            return;
        }
        completed_gpu_timings_.push_back({frame_number, duration_ms});
    }

    bool VulkanRenderDevice::take_completed_gpu_frame_timing(GpuFrameTiming& out) {
        if (completed_gpu_timings_.empty()) {
            return false;
        }
        out = completed_gpu_timings_.front();
        completed_gpu_timings_.pop_front();
        return true;
    }

} // namespace tgfx

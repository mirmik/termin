#include "tgfx2/pipeline_cache.hpp"
#include "tgfx2/render_context.hpp"
#include "tgfx2/vulkan/internal/device_failure.hpp"
#include "tgfx2/vulkan/vulkan_render_device.hpp"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
    struct Trace {
        VkResult submit_result = VK_SUCCESS;
        VkResult wait_result = VK_SUCCESS;
        VkResult reset_result = VK_SUCCESS;
        unsigned submits = 0;
        unsigned waits = 0;
        unsigned resets = 0;
    } trace;

    VKAPI_ATTR VkResult VKAPI_CALL
    queue_submit(VkQueue, uint32_t, const VkSubmitInfo*, VkFence) {
        ++trace.submits;
        return trace.submit_result;
    }

    VKAPI_ATTR VkResult VKAPI_CALL
    wait_for_fences(VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) {
        ++trace.waits;
        return trace.wait_result;
    }

    VKAPI_ATTR VkResult VKAPI_CALL reset_fences(VkDevice, uint32_t, const VkFence*) {
        ++trace.resets;
        return trace.reset_result;
    }

    template <class Call> bool throws(Call&& call) {
        try {
            call();
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    }

    bool test_submit_failure() {
        trace = {};
        trace.submit_result = VK_ERROR_DEVICE_LOST;
        tgfx::vulkan_detail::DeviceOps ops;
        ops.queue_submit = queue_submit;
        tgfx::vulkan_detail::DeviceFailureState failure;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;

        bool ok = throws([&] {
            tgfx::vulkan_detail::submit_or_fail(
                failure, ops, VK_NULL_HANDLE, submit, VK_NULL_HANDLE, "fault-injected submit");
        });
        ok &= failure.terminal() && failure.result() == VK_ERROR_DEVICE_LOST && trace.submits == 1;
        ok &= throws([&] {
            tgfx::vulkan_detail::submit_or_fail(
                failure, ops, VK_NULL_HANDLE, submit, VK_NULL_HANDLE, "retry submit");
        });
        // The retry is rejected before native submission, so no fence can be
        // left in an unsignalable wait cycle.
        return ok && trace.submits == 1;
    }

    bool test_prepare_failure(VkResult wait_result, VkResult reset_result) {
        trace = {};
        trace.wait_result = wait_result;
        trace.reset_result = reset_result;
        tgfx::vulkan_detail::DeviceOps ops;
        ops.wait_for_fences = wait_for_fences;
        ops.reset_fences = reset_fences;
        tgfx::vulkan_detail::DeviceFailureState failure;
        bool in_flight = true;

        bool ok = throws([&] {
            tgfx::vulkan_detail::prepare_fence_or_fail(failure,
                                                       ops,
                                                       VK_NULL_HANDLE,
                                                       VK_NULL_HANDLE,
                                                       in_flight,
                                                       "fault-injected wait",
                                                       "fault-injected reset");
        });
        const unsigned waits = trace.waits;
        const unsigned resets = trace.resets;
        ok &= failure.terminal() && in_flight;
        ok &= throws([&] {
            tgfx::vulkan_detail::prepare_fence_or_fail(failure,
                                                       ops,
                                                       VK_NULL_HANDLE,
                                                       VK_NULL_HANDLE,
                                                       in_flight,
                                                       "retry wait",
                                                       "retry reset");
        });
        ok &= trace.waits == waits && trace.resets == resets;
        ok &= wait_result == VK_SUCCESS ? (waits == 1 && resets == 1) : (waits == 1 && resets == 0);
        return ok;
    }

    bool test_prepare_success() {
        trace = {};
        tgfx::vulkan_detail::DeviceOps ops;
        ops.wait_for_fences = wait_for_fences;
        ops.reset_fences = reset_fences;
        tgfx::vulkan_detail::DeviceFailureState failure;
        bool in_flight = true;
        tgfx::vulkan_detail::prepare_fence_or_fail(failure,
                                                   ops,
                                                   VK_NULL_HANDLE,
                                                   VK_NULL_HANDLE,
                                                   in_flight,
                                                   "wait",
                                                   "reset");
        return !failure.terminal() && !in_flight && trace.waits == 1 && trace.resets == 1;
    }

    bool test_render_device_integration() {
        trace = {};
        trace.submit_result = VK_ERROR_DEVICE_LOST;
        tgfx::vulkan_detail::DeviceOps ops;
        ops.queue_submit = queue_submit;
        tgfx::VulkanRenderDevice device({}, ops);

        auto commands = device.create_command_list();
        commands->begin();
        commands->end();
        bool ok = throws([&] { device.submit(*commands); });
        ok &= device.has_terminal_error() && trace.submits == 1;
        ok &= throws([&] { device.submit(*commands); });
        ok &= throws([&] { (void)device.create_command_list(); });
        ok &= trace.submits == 1;
        // Cleanup remains allowed, but it cannot recover the fail-stop state.
        device.wait_idle();
        ok &= device.has_terminal_error();
        return ok;
    }

    constexpr VkResult injected_error = VK_ERROR_OUT_OF_DEVICE_MEMORY;

    VKAPI_ATTR VkResult VKAPI_CALL
    fail_allocate(VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer* out) {
        *out = VK_NULL_HANDLE;
        return injected_error;
    }

    VKAPI_ATTR VkResult VKAPI_CALL fail_reset(VkCommandBuffer, VkCommandBufferResetFlags) {
        return injected_error;
    }

    VKAPI_ATTR VkResult VKAPI_CALL fail_begin(VkCommandBuffer, const VkCommandBufferBeginInfo*) {
        return injected_error;
    }

    VKAPI_ATTR VkResult VKAPI_CALL fail_end(VkCommandBuffer) {
        return injected_error;
    }

    bool test_recording_failure(tgfx::vulkan_detail::DeviceOps ops, std::string_view operation) {
        trace = {};
        trace.submit_result = VK_ERROR_DEVICE_LOST;
        ops.queue_submit = queue_submit;
        tgfx::VulkanRenderDevice device({}, ops);
        tgfx::PipelineCache cache(device);
        tgfx::RenderContext2 context(device, cache);
        if (!tc_log_capture_start(8))
            return false;
        const bool failed = throws([&] {
            context.begin_frame();
            context.end_frame();
        });
        tc_log_record records[8];
        uint64_t dropped = 0;
        const auto count = tc_log_capture_drain(records, 8, &dropped);
        tc_log_capture_stop();
        const auto result = "VkResult=" + std::to_string(static_cast<int>(injected_error));
        bool diagnosed = false;
        for (size_t i = 0; i < count; ++i) {
            const std::string_view message(records[i].message);
            diagnosed |= records[i].level == TC_LOG_ERROR &&
                         message.find(operation) != std::string_view::npos &&
                         message.find(result) != std::string_view::npos;
        }
        return failed && diagnosed && dropped == 0 && !context.in_frame() && device.has_terminal_error() &&
               throws([&] { context.begin_frame(); }) && trace.submits == 0;
    }
}

int main() {
    const bool ok = test_submit_failure() &&
                    test_prepare_failure(VK_TIMEOUT, VK_SUCCESS) &&
                    test_prepare_failure(VK_SUCCESS, VK_ERROR_DEVICE_LOST) &&
                    test_prepare_success() &&
                    test_render_device_integration() &&
                    test_recording_failure({.allocate_command_buffers = fail_allocate}, "vkAllocateCommandBuffers") &&
                    test_recording_failure({.reset_command_buffer = fail_reset}, "vkResetCommandBuffer") &&
                    test_recording_failure({.begin_command_buffer = fail_begin}, "vkBeginCommandBuffer") &&
                    test_recording_failure({.end_command_buffer = fail_end}, "vkEndCommandBuffer");
    if (!ok) {
        std::fprintf(stderr, "Vulkan terminal device failure contract failed\n");
        return 1;
    }
    std::puts("Vulkan terminal recording/submit/fence failure contract passed");
    return 0;
}

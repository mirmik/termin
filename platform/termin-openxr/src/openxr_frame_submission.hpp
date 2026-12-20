#pragma once

#include <openxr/openxr.h>
#include <tcbase/profiler_scope.hpp>
#include <tcbase/tc_log.h>

namespace termin::openxr::detail {

    // One projection swapchain for both eyes. Always balance xrBeginFrame,
    // even when an acquired image could not be returned to the runtime.
    struct FrameSubmission {
        XrSwapchain acquired = XR_NULL_HANDLE;
        const XrCompositionLayerProjection* projection = nullptr;

        template <class Dispatch>
        bool finish(Dispatch& xr, XrSession session, XrTime display_time, XrEnvironmentBlendMode blend_mode,
                    uint64_t& rendered_frames) const {
            XrResult release = XR_SUCCESS;
            if (acquired != XR_NULL_HANDLE) {
                XrSwapchainImageReleaseInfo info{};
                info.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO;
                {
                    tc::ProfilerScope section("OpenXR Release Swapchain");
                    release = xr.release_swapchain_image(acquired, &info);
                }
                if (XR_FAILED(release))
                    tc_log_error("[OpenXR] xrReleaseSwapchainImage failed: %d", static_cast<int>(release));
            }

            const bool submit = acquired != XR_NULL_HANDLE && XR_SUCCEEDED(release) && projection;
            const auto* layer = reinterpret_cast<const XrCompositionLayerBaseHeader*>(projection);
            XrFrameEndInfo info{};
            info.type = XR_TYPE_FRAME_END_INFO;
            info.displayTime = display_time;
            info.environmentBlendMode = blend_mode;
            info.layerCount = submit ? 1 : 0;
            info.layers = submit ? &layer : nullptr;
            XrResult result;
            {
                tc::ProfilerScope section("OpenXR End Frame");
                result = xr.end_frame(session, &info);
            }
            if (XR_FAILED(result))
                tc_log_error("[OpenXR] xrEndFrame failed: %d", static_cast<int>(result));
            else if (submit)
                ++rendered_frames;

            // Ownership is uncertain after a failed release. Tear down the
            // session instead of retrying or blocking on the next acquisition.
            return XR_SUCCEEDED(release);
        }
    };

} // namespace termin::openxr::detail

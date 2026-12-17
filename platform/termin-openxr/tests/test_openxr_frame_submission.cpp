#include "openxr_frame_submission.hpp"

#include <cassert>
#include <string>

namespace {
    using termin::openxr::detail::FrameSubmission;

    const auto swapchain = reinterpret_cast<XrSwapchain>(1);
    const auto session = reinterpret_cast<XrSession>(2);

    struct Dispatch {
        std::string calls;
        XrResult release_result = XR_SUCCESS;
        XrResult end_result = XR_SUCCESS;
        const XrCompositionLayerProjection* expected = nullptr;

        XrResult release_swapchain_image(XrSwapchain chain, const XrSwapchainImageReleaseInfo* info) {
            assert(chain == swapchain);
            assert(info->type == XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO);
            calls += "release ";
            return release_result;
        }

        XrResult end_frame(XrSession handle, const XrFrameEndInfo* info) {
            assert(handle == session && info->type == XR_TYPE_FRAME_END_INFO);
            assert(info->displayTime == 123 && info->environmentBlendMode == XR_ENVIRONMENT_BLEND_MODE_OPAQUE);
            if (expected) {
                assert(info->layerCount == 1 && info->layers);
                assert(info->layers[0] == reinterpret_cast<const XrCompositionLayerBaseHeader*>(expected));
            } else {
                assert(info->layerCount == 0 && !info->layers);
            }
            calls += "end ";
            return end_result;
        }
    };
}

int main() {
    XrCompositionLayerProjection projection{};
    projection.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION;
    const FrameSubmission rendered{swapchain, &projection};
    uint64_t count = 5;
    Dispatch xr;
    auto finish = [&](FrameSubmission frame) {
        return frame.finish(xr, session, 123, XR_ENVIRONMENT_BLEND_MODE_OPAQUE, count);
    };

    xr.release_result = XR_ERROR_RUNTIME_FAILURE;
    const bool keep_running = finish(rendered);
    assert(!keep_running && xr.calls == "release end " && count == 5);

    xr = {};
    xr.expected = &projection;
    assert(finish(rendered));
    assert(xr.calls == "release end " && count == 6);

    xr.calls.clear();
    xr.end_result = XR_ERROR_RUNTIME_FAILURE;
    assert(finish(rendered));
    assert(xr.calls == "release end " && count == 6);

    xr = {};
    assert(finish({swapchain, nullptr}));
    assert(xr.calls == "release end " && count == 6);
    xr.calls.clear();
    assert(finish({}));
    assert(xr.calls == "end " && count == 6);
}

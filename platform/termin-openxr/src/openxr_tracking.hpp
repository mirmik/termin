#pragma once

#include "openxr_math.hpp"

#include <array>
#include <optional>

#include <tcbase/tc_log.h>
#include <termin/input/xr_input.hpp>

namespace termin::openxr::detail {

    struct TrackedView {
        XrView xr{};
        Pose3 in_reference;
    };

    using StereoViews = std::array<TrackedView, 2>;

    // Neither eye may reach the renderer or the compositor until both have
    // passed validation. A missing validity bit is normal during tracking loss.
    inline std::optional<StereoViews>
    locate_stereo_views(PFN_xrLocateViews locate, XrSession session, const XrViewLocateInfo& info) {
        std::array<XrView, 2> views{};
        for (auto& view : views)
            view.type = XR_TYPE_VIEW;
        XrViewState state{};
        state.type = XR_TYPE_VIEW_STATE;
        uint32_t count = 0;
        const XrResult result = locate(session, &info, &state, views.size(), &count, views.data());
        if (XR_FAILED(result) || count != views.size()) {
            tc_log_error("[OpenXR] xrLocateViews failed: result=%d, views=%u", result, count);
            return std::nullopt;
        }
        constexpr XrViewStateFlags required = XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
        if ((state.viewStateFlags & required) != required)
            return std::nullopt;

        StereoViews tracked;
        for (size_t eye = 0; eye < views.size(); ++eye) {
            tracked[eye].xr = views[eye];
            if (!try_convert_xr_pose(tracked[eye].xr.pose, tracked[eye].in_reference)) {
                tc_log_error("[OpenXR] invalid view[%zu] pose, skipping stereo layer", eye);
                return std::nullopt;
            }
        }
        return tracked;
    }

    inline void update_head_axes(const Pose3& head_in_origin, xr::XrRigInputState& state) {
        state.head_forward_in_origin = head_in_origin.forward_in_global();
        state.head_right_in_origin = head_in_origin.right_in_global();
        state.head_axes_active = true;
    }

    inline void locate_controller_pose(PFN_xrLocateSpace locate,
                                       XrSpace action_space,
                                       XrSpace reference_space,
                                       XrTime display_time,
                                       const Pose3& origin_from_reference,
                                       const char* hand,
                                       const char* action,
                                       xr::XrPoseState& out) {
        out.active = false;
        XrSpaceLocation location{};
        location.type = XR_TYPE_SPACE_LOCATION;
        const XrResult result = locate(action_space, reference_space, display_time, &location);
        if (XR_FAILED(result)) {
            tc_log_error("[OpenXR input] xrLocateSpace failed for %s %s: %d", hand, action, result);
            return;
        }
        constexpr XrSpaceLocationFlags required =
            XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        if ((location.locationFlags & required) != required)
            return;

        Pose3 in_reference;
        if (!try_convert_xr_pose(location.pose, in_reference)) {
            tc_log_error("[OpenXR input] invalid %s %s pose", hand, action);
            return;
        }
        out = {origin_from_reference * in_reference, true};
    }

} // namespace termin::openxr::detail

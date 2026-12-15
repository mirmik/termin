#include "openxr_tracking.hpp"

#include <cassert>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>

namespace {
    using namespace termin;
    using namespace termin::openxr;
    using namespace termin::openxr::detail;

    constexpr XrPosef identity{{0, 0, 0, 1}, {1, 2, -3}};
    constexpr XrViewStateFlags views_valid = XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
    constexpr XrSpaceLocationFlags hand_valid =
        XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;

    struct MockRuntime {
        XrPosef eyes[2]{identity, identity};
        XrPosef hand = identity;
        XrViewStateFlags view_flags = views_valid;
        XrSpaceLocationFlags hand_flags = hand_valid;
        XrResult result = XR_SUCCESS;
        uint32_t count = 2;
    } runtime;

    std::string last_error;

    XRAPI_ATTR XrResult XRAPI_CALL locate_views(
        XrSession, const XrViewLocateInfo*, XrViewState* state, uint32_t capacity, uint32_t* count, XrView* views) {
        assert(state->type == XR_TYPE_VIEW_STATE && capacity == 2);
        state->viewStateFlags = runtime.view_flags;
        *count = runtime.count;
        for (uint32_t eye = 0; eye < *count; ++eye) {
            assert(views[eye].type == XR_TYPE_VIEW);
            views[eye].pose = runtime.eyes[eye];
            views[eye].fov.angleLeft = -0.75f;
        }
        return runtime.result;
    }

    XRAPI_ATTR XrResult XRAPI_CALL locate_space(XrSpace, XrSpace, XrTime, XrSpaceLocation* location) {
        assert(location->type == XR_TYPE_SPACE_LOCATION);
        location->locationFlags = runtime.hand_flags;
        location->pose = runtime.hand;
        return runtime.result;
    }

    auto read_views() {
        return locate_stereo_views(locate_views, XR_NULL_HANDLE, {});
    }

    void read_hand(xr::XrPoseState& hand, const Pose3& alignment = {}) {
        locate_controller_pose(locate_space, XR_NULL_HANDLE, XR_NULL_HANDLE, 0, alignment, "right", "grip", hand);
    }

    void expect_vector(const Vec3& actual, const Vec3& expected) {
        assert((actual - expected).norm() < 1e-10);
    }

    void test_coordinate_parity() {
        // Independent basis change: a quarter turn around +X maps -Z to +Y.
        const Pose3 basis = Pose3::rotate_x(std::numbers::pi / 2);
        const Pose3 alignment = Pose3::rotate_z(-0.4);
        const Pose3 origin = Pose3::translation(5, 6, 7) * Pose3::rotate_y(0.3);
        const Pose3 xr_unit{{0.5, -0.5, 0.5, 0.5}, {1, 2, -3}};
        const Pose3 expected = alignment * basis * xr_unit * basis.inverse();

        for (const float scale :
             {0.5f, -2.0f, std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::max()}) {
            runtime.eyes[0] = runtime.hand = {{scale, -scale, scale, scale}, identity.position};
            const auto views = read_views();
            assert(views);
            const auto& left = views->front();
            const auto& submitted = left.xr.pose.orientation;
            assert(submitted.x == std::copysign(0.5f, scale) && submitted.y == -submitted.x &&
                   submitted.z == submitted.x && submitted.w == submitted.x);
            assert(left.xr.fov.angleLeft == -0.75f);
            expect_vector(views->back().in_reference.lin, {1, 3, 2});
            expect_vector(views->back().in_reference.forward_in_global(), Vec3::unit_y());

            xr::XrRigInputState state;
            update_head_axes(alignment * left.in_reference, state);
            assert(state.head_axes_active);
            expect_vector(state.head_forward_in_origin, expected.forward_in_global());
            expect_vector(state.head_right_in_origin, expected.right_in_global());

            auto& hand = state.right.grip_pose;
            read_hand(hand, alignment);
            assert(hand.active && hand.pose.is_finite());
            expect_vector(hand.pose.lin, expected.lin);
            expect_vector(hand.pose.forward_in_global(), expected.forward_in_global());
            expect_vector(hand.pose.right_in_global(), expected.right_in_global());

            const Mat44 view = (origin * alignment * left.in_reference).inverse().as_mat44();
            const Pose3 eye = origin * expected;
            assert(view.is_finite());
            expect_vector(view.transform_point(eye.lin), Vec3::zero());
            expect_vector(view.transform_direction(eye.forward_in_global()), Vec3::unit_y());
            expect_vector(view.transform_direction(eye.up_in_global()), Vec3::unit_z());
        }
    }

    void test_invalid_samples() {
        runtime = {};
        xr::XrPoseState hand;
        read_hand(hand);
        assert(hand.active);
        const Pose3 previous = hand.pose;
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        for (const XrPosef bad : {XrPosef{{}, {4, 5, 6}},
                                  XrPosef{{0, 0, nan, 1}, {4, 5, 6}},
                                  XrPosef{{0, 0, 0, -inf}, {4, 5, 6}},
                                  XrPosef{{0, 1, 0, 1}, {nan, 5, 6}},
                                  XrPosef{{0, 1, 0, 1}, {4, inf, 6}}}) {
            runtime.hand = bad;
            last_error.clear();
            read_hand(hand);
            assert(!hand.active && hand.pose.is_finite());
            assert(last_error.find("right grip") != std::string::npos);
            expect_vector(hand.pose.lin, previous.lin);
            expect_vector(hand.pose.forward_in_global(), previous.forward_in_global());
            for (int eye : {0, 1}) {
                runtime.eyes[eye] = bad;
                last_error.clear();
                assert(!read_views());
                assert(last_error.find(eye == 0 ? "view[0]" : "view[1]") != std::string::npos);
                runtime.eyes[eye] = identity;
            }
            runtime.hand = identity;
            read_hand(hand);
            assert(hand.active && read_views());
        }

        // Tracking loss is distinct from a malformed sample marked valid.
        last_error.clear();
        runtime.hand_flags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        runtime.view_flags = XR_VIEW_STATE_POSITION_VALID_BIT;
        read_hand(hand);
        assert(!hand.active && !read_views() && last_error.empty());

        runtime = {};
        runtime.count = 1;
        assert(!read_views());
        assert(last_error.find("xrLocateViews") != std::string::npos);
        runtime = {};
        runtime.result = XR_ERROR_RUNTIME_FAILURE;
        read_hand(hand);
        assert(!hand.active && last_error.find("xrLocateSpace") != std::string::npos);
        assert(!read_views() && last_error.find("xrLocateViews") != std::string::npos);
    }
} // namespace

int main() {
    tc_log_set_callback([](tc_log_level level, const char* message) {
        if (level == TC_LOG_ERROR)
            last_error = message;
    });
    test_coordinate_parity();
    test_invalid_samples();
    tc_log_set_callback(nullptr);
}

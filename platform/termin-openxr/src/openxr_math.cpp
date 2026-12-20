#include "openxr_math.hpp"

#if defined(TERMIN_OPENXR_HAS_HEADERS)

#include <cmath>

namespace termin::openxr {

    namespace {
        // OpenXR (+X right, -Z forward, +Y up) -> engine (+X right, +Y forward,
        // +Z up). This is a proper rotation, so it applies equally to positions
        // and the vector part of a quaternion. The scalar component is unchanged.
        Vec3 to_scene_basis(const Vec3& v) {
            return {v.x, -v.z, v.y};
        }
    } // namespace

    bool try_convert_xr_pose(XrPosef& pose, Pose3& in_reference) {
        const auto& p = pose.position;
        const auto& q = pose.orientation;
        const Vec3 position{p.x, p.y, p.z};
        Quat unit;
        if (!position.is_finite() || !Quat{q.x, q.y, q.z, q.w}.try_normalized(unit, 0.0))
            return false;

        const Vec3 axis = to_scene_basis({unit.x, unit.y, unit.z});
        in_reference = Pose3{{axis.x, axis.y, axis.z, unit.w}, to_scene_basis(position)};
        pose.orientation = {static_cast<float>(unit.x),
                            static_cast<float>(unit.y),
                            static_cast<float>(unit.z),
                            static_cast<float>(unit.w)};
        return true;
    }

    termin::Mat44 make_engine_projection_from_xr_fov(const XrFovf& fov, float near_z, float far_z) {
        constexpr double kPi = 3.14159265358979323846;
        const double tan_left = std::tan(static_cast<double>(fov.angleLeft));
        const double tan_right = std::tan(static_cast<double>(fov.angleRight));
        const double tan_down = std::tan(static_cast<double>(fov.angleDown));
        const double tan_up = std::tan(static_cast<double>(fov.angleUp));
        const double tan_width = tan_right - tan_left;
        const double tan_height = tan_up - tan_down;

        termin::Mat44 m = termin::Mat44::zero();
        if (std::abs(tan_width) < 1e-9 || std::abs(tan_height) < 1e-9 || far_z <= near_z) {
            return termin::Mat44::perspective(90.0 * kPi / 180.0, 1.0, near_z, far_z);
        }

        // Engine camera space is X-right, Y-forward, Z-up. OpenXR FOV angles
        // describe the same physical eye frustum in X-right, Y-up, -Z-forward.
        // Convert only the projection coefficients; keep the resulting matrix in
        // engine semantics so shaders may safely use view_pos.y as linear depth.
        m(0, 0) = 2.0 / tan_width;
        m(1, 0) = -(tan_right + tan_left) / tan_width;
        m(2, 1) = -2.0 / tan_height;
        m(1, 1) = (tan_up + tan_down) / tan_height;
        m(1, 2) = far_z / (far_z - near_z);
        m(3, 2) = -(far_z * near_z) / (far_z - near_z);
        m(1, 3) = 1.0;
        return m;
    }

} // namespace termin::openxr

#endif // defined(TERMIN_OPENXR_HAS_HEADERS)

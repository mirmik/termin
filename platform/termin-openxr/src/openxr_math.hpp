#pragma once

#if defined(TERMIN_OPENXR_HAS_HEADERS)

#include <openxr/openxr.h>

#include <termin/geom/pose3.hpp>

namespace termin::openxr {

    // On success the compositor gets a unit OpenXR orientation and the engine
    // gets the same rigid transform expressed in the scene coordinate system.
    bool try_convert_xr_pose(XrPosef& pose, Pose3& in_reference);

    termin::Mat44 make_engine_projection_from_xr_fov(const XrFovf& fov, float near_z, float far_z);

} // namespace termin::openxr

#endif // defined(TERMIN_OPENXR_HAS_HEADERS)

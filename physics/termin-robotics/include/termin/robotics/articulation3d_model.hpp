#pragma once

#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <termin/geom/pose3.hpp>
#include <termin/geom/screw3.hpp>
#include <termin/geom/spatial_inertia3.hpp>

namespace termin::robotics {

    inline constexpr std::size_t articulation_root_frame = std::numeric_limits<std::size_t>::max();

    struct ArticulationUnitLimits3D {
        std::optional<double> minimum;
        std::optional<double> maximum;
    };

    // One one-DOF kinematic unit and the spatial inertia rigidly attached to
    // its moving output frame. Units are in topological order. The root-frame
    // sentinel denotes the fixed world or the explicit floating-base frame.
    struct ArticulationUnit3D {
        std::size_t parent_unit = articulation_root_frame;
        Pose3 parent_to_unit_zero = Pose3::identity();
        // Motion twist at the moving frame origin. Canonical revolute and
        // prismatic twists at the joint origin are {axis, 0} and {0, axis}.
        // Translating the frame can add a linear part to a revolute twist.
        Screw3 motion_twist_at_unit = Screw3::zero();
        SpatialInertia3 inertia;
        ArticulationUnitLimits3D limits;
        std::string diagnostic_name;
    };

    struct Articulation3DState {
        std::vector<double> coordinates;
        std::vector<double> velocities;
    };

    // The local body twist is taken at the floating-base origin. Its six
    // entries precede the joint velocities in linear-then-angular order.
    struct ArticulationFloatingBase3D {
        SpatialInertia3 inertia;
        Pose3 pose_world = Pose3::identity();
        Screw3 velocity_local = Screw3::zero();
        std::string diagnostic_name;
    };

} // namespace termin::robotics

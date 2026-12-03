#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include <termin/robotics/articulation3d_model.hpp>

namespace termin {

    struct FEMWorldJointModel {
        std::uint64_t joint_entity_id;
        std::uint64_t body_entity_id;
        // Multiply a scene coordinate by this scale to get radians or metres.
        double coordinate_scale;
    };

    struct FEMWorldActuatorModel {
        std::size_t joint_index;
        double effort_limit;
        std::string diagnostic_name;
    };

    struct FEMWorldSphere {
        double radius;
    };

    struct FEMWorldBox {
        Vec3 half_size;
    };

    enum class FEMWorldColliderFrame {
        World,
        FloatingBase,
        ArticulationUnit,
    };

    struct FEMWorldColliderModel {
        std::uint64_t entity_id;
        std::string diagnostic_name;
        FEMWorldColliderFrame frame;
        // Index into units for ArticulationUnit. Unused for the other frames.
        std::size_t unit_index;
        Pose3 pose_in_frame;
        std::variant<FEMWorldSphere, FEMWorldBox> shape;
    };

    // Initial model for a world with one floating articulation. Joint arrays
    // and actuator indices use articulation order, not scene entity ids.
    // Positions, dimensions and velocities use SI units.
    struct FEMWorldModel {
        std::uint64_t base_entity_id;
        Vec3 gravity;
        double contact_friction_coefficient;
        bool adjacent_unit_collision_enabled;
        robotics::ArticulationFloatingBase3D floating_base;
        std::vector<robotics::ArticulationUnit3D> units;
        robotics::Articulation3DState initial_state;
        std::vector<FEMWorldJointModel> joints;
        std::vector<FEMWorldActuatorModel> actuators;
        std::vector<FEMWorldColliderModel> colliders;
    };

} // namespace termin

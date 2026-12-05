#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include <termin/robotics/articulation3d_model.hpp>

namespace termin::physics_world {

    struct JointModel {
        std::uint64_t joint_entity_id;
        std::uint64_t body_entity_id;
        // Multiply a scene coordinate by this scale to get radians or metres.
        double coordinate_scale;
    };

    struct ActuatorModel {
        std::size_t joint_index;
        double effort_limit;
        std::string diagnostic_name;
    };

    struct Sphere {
        double radius;
    };

    struct Box {
        Vec3 half_size;
    };

    enum class ColliderFrame {
        World,
        FloatingBase,
        ArticulationUnit,
        IndependentBody,
    };

    struct ColliderModel {
        std::uint64_t entity_id;
        std::string diagnostic_name;
        ColliderFrame frame;
        // Index into units for ArticulationUnit, or into the sequence of
        // successful add_body calls for IndependentBody.
        std::size_t frame_index;
        std::size_t articulation_index; // FloatingBase and ArticulationUnit only.
        Pose3 pose_in_frame;
        std::variant<Sphere, Box> shape;
    };

    struct ArticulationModel {
        std::uint64_t base_entity_id;
        robotics::ArticulationFloatingBase3D floating_base;
        std::vector<robotics::ArticulationUnit3D> units;
        robotics::Articulation3DState initial_state;
        std::vector<JointModel> joints;
        std::vector<ActuatorModel> actuators;
    };

    struct WorldModel {
        Vec3 gravity;
        double contact_friction_coefficient;
        bool adjacent_unit_collision_enabled;
        // Bodies and articulations are indexed in backend registration order.
        std::vector<ArticulationModel> articulations;
        std::vector<ColliderModel> colliders;
    };

} // namespace termin::physics_world

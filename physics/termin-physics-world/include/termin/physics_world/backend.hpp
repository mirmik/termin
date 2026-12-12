#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include <termin/physics_world/model.hpp>
#include <termin/physics_world/export.h>

namespace termin::robotics {
    class Articulation3D;
}

namespace termin::physics_world {

    struct BodyId {
        std::size_t value = robotics::articulation_root_frame;

        [[nodiscard]] explicit operator bool() const noexcept { return value != robotics::articulation_root_frame; }
        bool operator==(const BodyId&) const = default;
    };

    struct ArticulationId {
        std::size_t value = robotics::articulation_root_frame;

        [[nodiscard]] explicit operator bool() const noexcept { return value != robotics::articulation_root_frame; }
        bool operator==(const ArticulationId&) const = default;
    };

    struct BodyState {
        Pose3 pose = Pose3::identity();
        Screw3 velocity_local = Screw3::zero();
    };

    struct RevoluteJoint {
        BodyId body_a;
        Vec3 anchor_a;
        Vec3 axis_a;
        // An empty body_b places the second frame in world coordinates.
        BodyId body_b;
        Vec3 anchor_b;
        Vec3 axis_b;
    };

    struct ActuatorState {
        double effort_limit = 0.0;
        double applied_effort = 0.0;
        bool saturated = false;
    };

    struct ContactPoint {
        BodyId body;
        ArticulationId articulation;
        // The root-frame sentinel denotes the floating base. If both IDs
        // are empty, this point belongs to static world geometry.
        std::size_t unit = robotics::articulation_root_frame;
        Vec3 position_world;
    };

    // Caller-defined pair identity. The empty pair disables persistence.
    using ContactGroup = std::array<std::uint64_t, 2>;
    using ContactGroupFilter = std::function<bool(const ContactGroup&)>;

    struct Contact {
        std::uint64_t key;
        ContactGroup group_key{};
        ContactPoint point_a;
        ContactPoint point_b;
        Vec3 normal_from_a_to_b_world;
        double signed_gap;
        double friction_coefficient;
    };

    struct ContactSummary {
        std::size_t count = 0;
        std::size_t active_count = 0;
        std::size_t sliding_count = 0;
        std::size_t cached_count = 0;
        std::size_t warm_started_count = 0;
        double minimum_gap = 0.0;
        double normal_impulse_sum = 0.0;
        double normal_reaction_sum = 0.0;
        double normal_reaction_linf = 0.0;
        double tangent_impulse_sum = 0.0;
        double tangent_speed_linf = 0.0;
        double friction_capacity_sum = 0.0;
        double friction_work = 0.0;
    };

    struct BackendOption {
        std::string_view name;
        std::variant<int, bool, double> value;
    };

    // A backend instance owns one run of a physics world. Handles remain
    // valid for that run, and the scene retains the mapping to its entities.
    // Backends log a diagnostic when rejecting input or failing a step.
    // Version the plugin factory signature when the compiled model layout changes.
    inline namespace abi_v3 {
    class WorldBackend {
    public:
        virtual ~WorldBackend() = default;

        virtual bool configure(std::span<const BackendOption> options) = 0;
        virtual BodyId add_body(const SpatialInertia3& inertia, BodyState initial, Vec3 gravity,
                                std::string_view name) = 0;
        virtual bool add_revolute_joint(const RevoluteJoint& joint, std::string_view name) = 0;
        // Borrow the scene's compiled kinematics for the lifetime of the
        // backend. This is also the readback model for existing controllers.
        virtual ArticulationId add_articulation(robotics::Articulation3D& kinematics,
                                               std::span<const ActuatorModel> actuators,
                                               Vec3 gravity, std::string_view name) = 0;
        // The portable snapshot is optional for worlds on the legacy path.
        virtual bool finalize(const WorldModel* model, std::string_view model_diagnostic = {}) = 0;

        [[nodiscard]] virtual BodyState body_state(BodyId body) const noexcept = 0;
        virtual bool set_body_velocity(BodyId body, Screw3 velocity_local) noexcept = 0;
        virtual bool set_base_velocity(ArticulationId articulation, Screw3 velocity_local) noexcept = 0;
        virtual void set_body_wrench(BodyId body, Screw3 wrench_at_body_origin_world) noexcept = 0;
        [[nodiscard]] virtual double body_energy(BodyId body) const noexcept = 0;
        [[nodiscard]] virtual double articulation_energy(ArticulationId articulation) const noexcept = 0;
        [[nodiscard]] virtual Vec3 articulation_gravity(ArticulationId articulation) const noexcept = 0;

        [[nodiscard]] virtual ActuatorState actuator_state(ArticulationId articulation,
                                                          std::size_t channel) const noexcept = 0;
        virtual bool set_actuator_command(ArticulationId articulation, std::size_t channel, double effort,
                                         std::optional<double> effort_limit = std::nullopt) noexcept = 0;

        [[nodiscard]] virtual bool uses_scene_contacts() const noexcept = 0;
        // Queries are synchronous. Never store the filter past this call.
        // An empty filter drops all groups absent from the fresh contacts.
        virtual bool set_contacts(std::span<const Contact> contacts, const ContactGroupFilter& is_live) = 0;
        [[nodiscard]] virtual ContactSummary contact_summary() const noexcept = 0;
        virtual bool step(double dt) = 0;
    };

    } // namespace abi_v3

    using WorldBackendFactory = std::unique_ptr<WorldBackend> (*)();

    // A native module keeps this object at a stable address from init until
    // shutdown. One registration owns one stable scene backend ID.
    class TERMIN_PHYSICS_WORLD_EXPORT WorldBackendRegistration {
    public:
        WorldBackendRegistration() = default;
        WorldBackendRegistration(const WorldBackendRegistration&) = delete;
        WorldBackendRegistration& operator=(const WorldBackendRegistration&) = delete;

        [[nodiscard]] bool register_factory(std::string_view id, WorldBackendFactory factory);
        // Busy factories remain registered. Retry after all world handles have
        // been destroyed. A successful call permits unloading the module.
        [[nodiscard]] bool try_unregister();
    };

    // Process-lifetime registration for built-in backends.
    [[nodiscard]] TERMIN_PHYSICS_WORLD_EXPORT bool
    register_world_backend(std::string_view id, WorldBackendFactory factory);
    [[nodiscard]] TERMIN_PHYSICS_WORLD_EXPORT std::shared_ptr<WorldBackend>
    acquire_world_backend(std::string_view id);

} // namespace termin::physics_world

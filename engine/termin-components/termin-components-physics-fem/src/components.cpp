#include <termin/physics_fem/articulation_scene.hpp>
#include <termin/physics_fem/components.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string_view>

#include <components/articulation_component.hpp>
#include <components/kinematic_unit_component.hpp>
#include <tc_inspect_cpp.hpp>
#include <tcbase/tc_log.hpp>
#include <termin/entity/component_registry.hpp>
#include <termin/geom/general_transform3.hpp>
#include <termin/robotics/articulation3d.hpp>
#include <termin/robotics/inverse_dynamics_control.hpp>
#include <termin/robotics/servo_control.hpp>

#if TERMIN_ENABLE_QOPT_WORLD
#include <termin/physics_world_qopt/register.hpp>
#endif

#include <termin/render/debug_geometry.hpp>
#include <termin/tc_scene.hpp>

namespace termin {
    namespace {

        constexpr const char* module_owner = "termin-components-physics-fem";

        DebugGeometryTypeRegistration& fem_joint_debug_geometry_type() {
            static DebugGeometryTypeRegistration registration("physics.fem.joints", "FEM Joints", "Physics", true);
            return registration;
        }

        Vec3 vec3(tc_vec3 value) {
            return {value.x, value.y, value.z};
        }

        tc_vec3 tcvec3(Vec3 value) {
            return {value.x, value.y, value.z};
        }

        void register_collision_layer_mask_field(tc::InspectFacetBuilder& inspect) {
            tc::InspectFieldInfo info;
            info.type_name = "FEMPhysicsWorldComponent";
            info.path = "collision_layer_mask";
            info.label = "Collision Layers";
            info.kind = "layer_mask";
            info.getter = [](void* object) -> tc_value {
                auto* world = static_cast<FEMPhysicsWorldComponent*>(object);
                char buffer[32];
                std::snprintf(
                    buffer, sizeof(buffer), "0x%llx", static_cast<unsigned long long>(world->collision_layer_mask));
                return tc_value_string(buffer);
            };
            info.setter = [](void* object, tc_value value, void*) -> bool {
                auto* world = static_cast<FEMPhysicsWorldComponent*>(object);
                if (value.type == TC_VALUE_STRING && value.data.s != nullptr) {
                    world->collision_layer_mask = std::strtoull(value.data.s, nullptr, 0);
                    return true;
                }
                if (value.type == TC_VALUE_INT) {
                    world->collision_layer_mask = static_cast<std::uint64_t>(value.data.i);
                    return true;
                }
                return false;
            };
            (void)inspect.add_field(std::move(info));
        }

        template <typename Component>
        void stage_double(tc::InspectFacetBuilder& inspect,
                          double Component::*member,
                          const char* type_name,
                          const char* path,
                          const char* label,
                          double min,
                          double max,
                          double step) {
            tc::stage_inspect_field(inspect, member, type_name, path, label, "double", min, max, step);
        }

        FEMRigidBodyComponent*
        find_body_component(const TcSceneRef& scene, const std::string& entity_name, const char* joint_type) {
            if (entity_name.empty()) {
                tc::Log::error("[%s] body entity name is empty", joint_type);
                return nullptr;
            }
            Entity entity = scene.find_entity_by_name(entity_name);
            if (!entity.valid()) {
                tc::Log::error("[%s] body entity '%s' was not found", joint_type, entity_name.c_str());
                return nullptr;
            }
            FEMRigidBodyComponent* body = entity.get_component<FEMRigidBodyComponent>();
            if (body == nullptr) {
                tc::Log::error("[%s] entity '%s' has no FEMRigidBodyComponent", joint_type, entity_name.c_str());
            }
            return body;
        }

    } // namespace

    FEMArticulationComponent::FEMArticulationComponent()
        : CxxComponent("FEMArticulationComponent") {}

    FEMArticulationComponent::~FEMArticulationComponent() = default;

    void FEMArticulationComponent::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<FEMArticulationComponent>(
            "FEMArticulationComponent", module_owner, "Component");
        descriptor.category("Physics");
        tc::stage_inspect_field_choices(descriptor.inspect(),
                                        &FEMArticulationComponent::base_mode,
                                        "FEMArticulationComponent",
                                        "base_mode",
                                        "Base Mode",
                                        "enum",
                                        {{"0", "Fixed"}, {"1", "Floating"}});
        (void)descriptor.commit();
    }

    void FEMArticulationComponent::on_destroy() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_destroy();
    }

    void FEMArticulationComponent::on_removed() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_removed();
    }

    bool FEMArticulationComponent::initialized() const noexcept {
        return articulation_ != nullptr && static_cast<bool>(backend_articulation_);
    }

    std::size_t FEMArticulationComponent::unit_count() const noexcept {
        return articulation_ != nullptr ? articulation_->unit_count() : 0;
    }

    double FEMArticulationComponent::total_energy() const noexcept {
        return initialized() ? world_->backend_->articulation_energy(backend_articulation_)
                             : std::numeric_limits<double>::quiet_NaN();
    }

    robotics::Articulation3D* FEMArticulationComponent::articulation() noexcept {
        return articulation_.get();
    }

    const robotics::Articulation3D* FEMArticulationComponent::articulation() const noexcept {
        return articulation_.get();
    }

    std::shared_ptr<robotics::Articulation3D> FEMArticulationComponent::articulation_shared() const noexcept {
        return articulation_;
    }

    Vec3 FEMArticulationComponent::gravity_world() const noexcept {
        return initialized() ? world_->backend_->articulation_gravity(backend_articulation_) : Vec3::zero();
    }

    std::vector<std::size_t> FEMArticulationComponent::actuator_dof_indices() const {
        std::vector<std::size_t> result;
        result.reserve(motors_.size());
        for (const auto* motor : motors_) {
            result.push_back(motor->dof_index_);
        }
        return result;
    }

    std::vector<double> FEMArticulationComponent::actuator_effort_limits() const {
        std::vector<double> result;
        result.reserve(motors_.size());
        for (const auto* motor : motors_) {
            result.push_back(world_->backend_->actuator_state(backend_articulation_, motor->channel_index_).effort_limit);
        }
        return result;
    }

    bool FEMArticulationComponent::apply_inverse_dynamics_control(
        const robotics::InverseDynamicsControlResult3D& control) noexcept {
        if (motors_.empty() || !control.ok() || control.actuator_dofs.size() != motors_.size() ||
            control.actuator_effort.size() != motors_.size()) {
            tc::Log::error("[FEMArticulationComponent] rejected inverse-dynamics motor commands");
            return false;
        }
        for (std::size_t index = 0; index < motors_.size(); ++index) {
            const auto* motor = motors_[index];
            if (motor->dof_index_ != control.actuator_dofs[index] || !std::isfinite(control.actuator_effort[index])) {
                tc::Log::error("[FEMArticulationComponent] invalid inverse-dynamics actuator binding or effort");
                return false;
            }
        }
        for (std::size_t index = 0; index < motors_.size(); ++index) {
            if (!world_->backend_->set_actuator_command(backend_articulation_, index, control.actuator_effort[index])) {
                return false;
            }
        }
        for (std::size_t index = 0; index < motors_.size(); ++index) {
            motors_[index]->commanded_effort = control.actuator_effort[index];
        }
        return true;
    }

    FEMArticulationMotorComponent::FEMArticulationMotorComponent()
        : CxxComponent("FEMArticulationMotorComponent") {}

    void FEMArticulationMotorComponent::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<FEMArticulationMotorComponent>(
            "FEMArticulationMotorComponent", module_owner, "Component");
        descriptor.category("Physics");
        auto& inspect = descriptor.inspect();
        stage_double(inspect,
                     &FEMArticulationMotorComponent::commanded_effort,
                     "FEMArticulationMotorComponent",
                     "commanded_effort",
                     "Commanded Effort",
                     -1.0e9,
                     1.0e9,
                     0.1);
        stage_double(inspect,
                     &FEMArticulationMotorComponent::maximum_effort,
                     "FEMArticulationMotorComponent",
                     "maximum_effort",
                     "Maximum Effort",
                     0.0,
                     1.0e9,
                     0.1);
        (void)descriptor.commit();
    }

    void FEMArticulationMotorComponent::on_destroy() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_destroy();
    }

    void FEMArticulationMotorComponent::on_removed() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_removed();
    }

    bool FEMArticulationMotorComponent::initialized() const noexcept {
        return world_ != nullptr && articulation_ != nullptr && static_cast<bool>(backend_articulation_);
    }

    double FEMArticulationMotorComponent::applied_effort() const noexcept {
        return initialized() ? world_->backend_->actuator_state(backend_articulation_, channel_index_).applied_effort
                             : std::numeric_limits<double>::quiet_NaN();
    }

    double FEMArticulationMotorComponent::power() const noexcept {
        if (!initialized()) {
            return std::numeric_limits<double>::quiet_NaN();
        }
        const robotics::Articulation3DState& state = articulation_->state();
        if (joint_index_ >= state.velocities.size()) {
            return std::numeric_limits<double>::quiet_NaN();
        }
        return applied_effort() * state.velocities[joint_index_];
    }

    bool FEMArticulationMotorComponent::saturated() const noexcept {
        return initialized() && world_->backend_->actuator_state(backend_articulation_, channel_index_).saturated;
    }

    FEMJointLimitComponent::FEMJointLimitComponent()
        : CxxComponent("FEMJointLimitComponent") {}

    void FEMJointLimitComponent::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<FEMJointLimitComponent>(
            "FEMJointLimitComponent", module_owner, "Component");
        descriptor.category("Physics");
        auto& inspect = descriptor.inspect();
        tc::stage_inspect_field(inspect,
                                &FEMJointLimitComponent::minimum_enabled,
                                "FEMJointLimitComponent",
                                "minimum_enabled",
                                "Minimum Enabled",
                                "bool");
        stage_double(inspect,
                     &FEMJointLimitComponent::minimum_coordinate,
                     "FEMJointLimitComponent",
                     "minimum_coordinate",
                     "Minimum Coordinate",
                     -1.0e9,
                     1.0e9,
                     0.1);
        tc::stage_inspect_field(inspect,
                                &FEMJointLimitComponent::maximum_enabled,
                                "FEMJointLimitComponent",
                                "maximum_enabled",
                                "Maximum Enabled",
                                "bool");
        stage_double(inspect,
                     &FEMJointLimitComponent::maximum_coordinate,
                     "FEMJointLimitComponent",
                     "maximum_coordinate",
                     "Maximum Coordinate",
                     -1.0e9,
                     1.0e9,
                     0.1);
        (void)descriptor.commit();
    }

    FEMJointServoComponent::FEMJointServoComponent()
        : CxxComponent("FEMJointServoComponent") {}

    void FEMJointServoComponent::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<FEMJointServoComponent>(
            "FEMJointServoComponent", module_owner, "Component");
        descriptor.category("Control");
        auto& inspect = descriptor.inspect();
        tc::stage_inspect_field(inspect,
                                &FEMJointServoComponent::position_control_enabled,
                                "FEMJointServoComponent",
                                "position_control_enabled",
                                "Position Control",
                                "bool");
        tc::stage_inspect_field(inspect,
                                &FEMJointServoComponent::integral_control_enabled,
                                "FEMJointServoComponent",
                                "integral_control_enabled",
                                "Integral Control",
                                "bool");
        stage_double(inspect,
                     &FEMJointServoComponent::target_coordinate,
                     "FEMJointServoComponent",
                     "target_coordinate",
                     "Target Coordinate",
                     -1.0e9,
                     1.0e9,
                     0.1);
        stage_double(inspect,
                     &FEMJointServoComponent::target_velocity,
                     "FEMJointServoComponent",
                     "target_velocity",
                     "Target Velocity",
                     -1.0e9,
                     1.0e9,
                     0.1);
        stage_double(inspect,
                     &FEMJointServoComponent::position_gain,
                     "FEMJointServoComponent",
                     "position_gain",
                     "Position Gain",
                     0.0,
                     1.0e9,
                     0.1);
        stage_double(inspect,
                     &FEMJointServoComponent::integral_gain,
                     "FEMJointServoComponent",
                     "integral_gain",
                     "Integral Gain",
                     0.0,
                     1.0e9,
                     0.1);
        stage_double(inspect,
                     &FEMJointServoComponent::maximum_integral_effort,
                     "FEMJointServoComponent",
                     "maximum_integral_effort",
                     "Maximum Integral Effort",
                     0.0,
                     1.0e9,
                     0.1);
        stage_double(inspect,
                     &FEMJointServoComponent::velocity_gain,
                     "FEMJointServoComponent",
                     "velocity_gain",
                     "Velocity Gain",
                     0.0,
                     1.0e9,
                     0.1);
        stage_double(inspect,
                     &FEMJointServoComponent::feed_forward_effort,
                     "FEMJointServoComponent",
                     "feed_forward_effort",
                     "Feed-forward Effort",
                     -1.0e9,
                     1.0e9,
                     0.1);
        (void)descriptor.commit();
    }

    void FEMJointServoComponent::on_destroy() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_destroy();
    }

    void FEMJointServoComponent::on_removed() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_removed();
    }

    bool FEMJointServoComponent::initialized() const noexcept {
        Entity joint_entity = joint_entity_;
        return world_ != nullptr && joint_entity.valid() &&
               joint_entity.get_component<KinematicUnitComponent>() != nullptr && motor_component_ != nullptr &&
               articulation_ != nullptr;
    }

    double FEMJointServoComponent::position_error() const noexcept {
        Entity joint_entity = joint_entity_;
        KinematicUnitComponent* joint =
            joint_entity.valid() ? joint_entity.get_component<KinematicUnitComponent>() : nullptr;
        return joint != nullptr ? target_coordinate - joint->get_coordinate() : std::numeric_limits<double>::quiet_NaN();
    }

    double FEMJointServoComponent::commanded_effort() const noexcept {
        return initialized() ? commanded_effort_ : std::numeric_limits<double>::quiet_NaN();
    }

    double FEMJointServoComponent::position_effort() const noexcept {
        return initialized() ? position_effort_ : std::numeric_limits<double>::quiet_NaN();
    }

    double FEMJointServoComponent::velocity_effort() const noexcept {
        return initialized() ? velocity_effort_ : std::numeric_limits<double>::quiet_NaN();
    }

    double FEMJointServoComponent::integral_effort() const noexcept {
        return initialized() ? integral_effort_ : std::numeric_limits<double>::quiet_NaN();
    }

    FEMRigidBodyComponent::FEMRigidBodyComponent()
        : CxxComponent("FEMRigidBodyComponent") {}

    void FEMRigidBodyComponent::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<FEMRigidBodyComponent>(
            "FEMRigidBodyComponent", module_owner, "Component");
        descriptor.category("Physics");
        auto& inspect = descriptor.inspect();
        stage_double(inspect, &FEMRigidBodyComponent::mass, "FEMRigidBodyComponent", "mass", "Mass", 0.001, 1.0e9, 0.1);
        tc::stage_inspect_field(inspect,
                                &FEMRigidBodyComponent::inertia_diagonal,
                                "FEMRigidBodyComponent",
                                "inertia_diagonal",
                                "Inertia (diagonal)",
                                "vec3");
        stage_double(inspect,
                     &FEMRigidBodyComponent::linear_damping,
                     "FEMRigidBodyComponent",
                     "linear_damping",
                     "Linear Damping",
                     0.0,
                     1.0e9,
                     0.01);
        stage_double(inspect,
                     &FEMRigidBodyComponent::angular_damping,
                     "FEMRigidBodyComponent",
                     "angular_damping",
                     "Angular Damping",
                     0.0,
                     1.0e9,
                     0.01);
        (void)descriptor.commit();
    }

    void FEMRigidBodyComponent::on_destroy() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_destroy();
    }

    void FEMRigidBodyComponent::on_removed() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_removed();
    }

    bool FEMRigidBodyComponent::initialized() const noexcept {
        return world_ != nullptr && (body_ || articulation_ != nullptr);
    }

    Screw3 FEMRigidBodyComponent::velocity_local() const noexcept {
        if (body_) {
            return world_->backend_->body_state(body_).velocity_local;
        }
        if (articulation_ == nullptr) {
            return Screw3::zero();
        }
        if (articulation_base_) {
            const auto& base = articulation_->floating_base();
            return base.has_value() ? base->velocity_local : Screw3::zero();
        }
        const auto& velocities = articulation_->unit_velocities_local();
        return articulation_unit_index_ < velocities.size() ? velocities[articulation_unit_index_] : Screw3::zero();
    }

    bool FEMRigidBodyComponent::set_velocity_local(Screw3 velocity) noexcept {
        if (body_) {
            return world_->backend_->set_body_velocity(body_, velocity);
        }
        if (articulation_ != nullptr && articulation_base_) {
            return world_->backend_->set_base_velocity(backend_articulation_, velocity);
        }
        if (articulation_ != nullptr) {
            tc::Log::error("[FEMRigidBodyComponent] articulation unit velocity is "
                           "determined by reduced coordinates");
            return false;
        } else {
            tc::Log::error("[FEMRigidBodyComponent] cannot set velocity before the body "
                           "is initialized");
            return false;
        }
    }

    FEMFixedJointComponent::FEMFixedJointComponent()
        : CxxComponent("FEMFixedJointComponent") {
        install_render_lifecycle(&_c);
    }

    void FEMFixedJointComponent::register_type() {
        (void)fem_joint_debug_geometry_type();
        auto descriptor = ComponentTypeDescriptorBuilder::native<FEMFixedJointComponent>(
            "FEMFixedJointComponent", module_owner, "Component");
        descriptor.category("Physics");
        auto& inspect = descriptor.inspect();
        tc::stage_inspect_field(inspect,
                                &FEMFixedJointComponent::body_entity_name,
                                "FEMFixedJointComponent",
                                "body_entity_name",
                                "Body Entity",
                                "string");
        tc::stage_inspect_field(inspect,
                                &FEMFixedJointComponent::joint_axis_in_body,
                                "FEMFixedJointComponent",
                                "joint_axis_in_body",
                                "Joint Axis (in Body)",
                                "vec3");
        stage_double(inspect,
                     &FEMFixedJointComponent::damping,
                     "FEMFixedJointComponent",
                     "damping",
                     "Angular Damping",
                     0.0,
                     1.0e9,
                     0.01);
        (void)descriptor.commit();
    }

    void FEMFixedJointComponent::on_destroy() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_destroy();
    }

    void FEMFixedJointComponent::on_removed() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_removed();
    }

    void FEMFixedJointComponent::prepare_render(const RenderPrepareContext& context) {
        DebugGeometryDrawer drawer = context.debug_geometry(fem_joint_debug_geometry_type().type_id());
        if (!drawer) {
            return;
        }

        const Vec3 anchor = entity().transform().global_position();
        Vec3 body_position;
        if (body_) {
            body_position = world_->backend_->body_state(body_).pose.lin;
        } else {
            const Entity body_entity = entity().scene().find_entity_by_name(body_entity_name);
            if (!body_entity.valid()) {
                return;
            }
            body_position = body_entity.transform().global_position();
        }
        drawer.line(anchor, body_position, SrgbColor{0.8f, 0.8f, 0.2f, 1.0f}, false);
        drawer.wire_sphere(anchor, 0.05, SrgbColor{1.0f, 0.5f, 0.0f, 1.0f}, 8, false);
    }

    FEMRevoluteJointComponent::FEMRevoluteJointComponent()
        : CxxComponent("FEMRevoluteJointComponent") {
        install_render_lifecycle(&_c);
    }

    void FEMRevoluteJointComponent::register_type() {
        (void)fem_joint_debug_geometry_type();
        auto descriptor = ComponentTypeDescriptorBuilder::native<FEMRevoluteJointComponent>(
            "FEMRevoluteJointComponent", module_owner, "Component");
        descriptor.category("Physics");
        auto& inspect = descriptor.inspect();
        tc::stage_inspect_field(inspect,
                                &FEMRevoluteJointComponent::body_a_entity_name,
                                "FEMRevoluteJointComponent",
                                "body_a_entity_name",
                                "Body A",
                                "string");
        tc::stage_inspect_field(inspect,
                                &FEMRevoluteJointComponent::body_b_entity_name,
                                "FEMRevoluteJointComponent",
                                "body_b_entity_name",
                                "Body B",
                                "string");
        tc::stage_inspect_field(inspect,
                                &FEMRevoluteJointComponent::joint_offset_in_body_a,
                                "FEMRevoluteJointComponent",
                                "joint_offset_in_body_a",
                                "Joint Offset (in Body A)",
                                "vec3");
        tc::stage_inspect_field(inspect,
                                &FEMRevoluteJointComponent::joint_axis_in_body_a,
                                "FEMRevoluteJointComponent",
                                "joint_axis_in_body_a",
                                "Joint Axis (in Body A)",
                                "vec3");
        stage_double(inspect,
                     &FEMRevoluteJointComponent::damping,
                     "FEMRevoluteJointComponent",
                     "damping",
                     "Damping",
                     0.0,
                     1.0e9,
                     0.01);
        (void)descriptor.commit();
    }

    void FEMRevoluteJointComponent::on_destroy() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_destroy();
    }

    void FEMRevoluteJointComponent::on_removed() {
        if (world_ != nullptr) {
            world_->detach(*this);
        }
        CxxComponent::on_removed();
    }

    void FEMRevoluteJointComponent::prepare_render(const RenderPrepareContext& context) {
        DebugGeometryDrawer drawer = context.debug_geometry(fem_joint_debug_geometry_type().type_id());
        if (!drawer) {
            return;
        }

        Vec3 joint_position;
        Vec3 body_a_position;
        Vec3 body_b_position;
        if (body_a_ && body_b_) {
            const Pose3 pose_a = world_->backend_->body_state(body_a_).pose;
            joint_position = pose_a.transform_point(vec3(joint_offset_in_body_a));
            body_a_position = pose_a.lin;
            body_b_position = world_->backend_->body_state(body_b_).pose.lin;
        } else {
            const TcSceneRef scene = entity().scene();
            const Entity body_a_entity = scene.find_entity_by_name(body_a_entity_name);
            const Entity body_b_entity = scene.find_entity_by_name(body_b_entity_name);
            if (!body_a_entity.valid() || !body_b_entity.valid()) {
                return;
            }
            joint_position = body_a_entity.transform().transform_point(vec3(joint_offset_in_body_a));
            body_a_position = body_a_entity.transform().global_position();
            body_b_position = body_b_entity.transform().global_position();
        }

        drawer.line(joint_position, body_a_position, SrgbColor{0.2f, 0.8f, 0.8f, 1.0f}, false);
        drawer.line(joint_position, body_b_position, SrgbColor{0.8f, 0.2f, 0.8f, 1.0f}, false);
        drawer.wire_sphere(joint_position, 0.05, SrgbColor{0.2f, 0.8f, 0.2f, 1.0f}, 8, false);
    }

    FEMPhysicsWorldComponent::FEMPhysicsWorldComponent()
        : CxxComponent("FEMPhysicsWorldComponent") {
        set_has_fixed_update(true);
        (void)set_fixed_update_priority(fixed_update_priority::physics);
    }

    void FEMPhysicsWorldComponent::register_type() {
#if TERMIN_ENABLE_QOPT_WORLD
        if (!physics_world_qopt::register_backend()) {
            tc::Log::error("[FEMPhysicsWorldComponent] could not register the built-in QOpt backend");
        }
#endif
        auto descriptor = ComponentTypeDescriptorBuilder::native<FEMPhysicsWorldComponent>(
            "FEMPhysicsWorldComponent", module_owner, "Component");
        descriptor.category("Physics");
        auto& inspect = descriptor.inspect();
        tc::stage_inspect_field(inspect,
                                &FEMPhysicsWorldComponent::backend_id,
                                "FEMPhysicsWorldComponent",
                                "backend_id",
                                "Physics Backend",
                                "string");
        tc::stage_inspect_field_choices(inspect,
                                        &FEMPhysicsWorldComponent::scope,
                                        "FEMPhysicsWorldComponent",
                                        "scope",
                                        "World Scope",
                                        "enum",
                                        {{"0", "Scene"}, {"1", "Subtree"}});
        tc::stage_inspect_field(
            inspect, &FEMPhysicsWorldComponent::gravity, "FEMPhysicsWorldComponent", "gravity", "Gravity", "vec3");
        stage_double(inspect,
                     &FEMPhysicsWorldComponent::contact_friction_coefficient,
                     "FEMPhysicsWorldComponent",
                     "contact_friction_coefficient",
                     "Contact Friction",
                     0.0,
                     10.0,
                     0.01);
        tc::stage_inspect_field(inspect,
                                &FEMPhysicsWorldComponent::contact_friction_cone_facets,
                                "FEMPhysicsWorldComponent",
                                "contact_friction_cone_facets",
                                "Friction Cone Facets",
                                "int",
                                4.0,
                                64.0,
                                2.0);
        tc::stage_inspect_field(inspect,
                                &FEMPhysicsWorldComponent::experimental_single_pass_contacts,
                                "FEMPhysicsWorldComponent",
                                "experimental_single_pass_contacts",
                                "Single-Pass Contacts (Experimental)",
                                "bool");
        stage_double(inspect,
                     &FEMPhysicsWorldComponent::mujoco_contact_time_constant,
                     "FEMPhysicsWorldComponent", "mujoco_contact_time_constant",
                     "MuJoCo Contact Time Constant", 0.001, 1.0, 0.001);
        stage_double(inspect,
                     &FEMPhysicsWorldComponent::mujoco_contact_damping_ratio,
                     "FEMPhysicsWorldComponent", "mujoco_contact_damping_ratio",
                     "MuJoCo Contact Damping Ratio", 0.001, 10.0, 0.01);
        tc::stage_inspect_field(inspect,
                                &FEMPhysicsWorldComponent::mujoco_noslip_iterations,
                                "FEMPhysicsWorldComponent", "mujoco_noslip_iterations",
                                "MuJoCo NoSlip Iterations", "int", 0.0, 100.0, 1.0);
        register_collision_layer_mask_field(inspect);
        tc::stage_inspect_field(inspect,
                                &FEMPhysicsWorldComponent::adjacent_unit_collision_enabled,
                                "FEMPhysicsWorldComponent",
                                "adjacent_unit_collision_enabled",
                                "Adjacent Link Collision",
                                "bool");
        (void)descriptor.commit();
    }

    void FEMPhysicsWorldComponent::start() {
        CxxComponent::start();
        initialized_ = rebuild_simulation();
        if (!initialized_) {
            tc::Log::error("[FEMPhysicsWorldComponent] could not initialize physics backend '%s'", backend_id.c_str());
        }
    }

    void FEMPhysicsWorldComponent::fixed_update(float dt) {
        if (!initialized_ || !enabled()) {
            return;
        }
        if (!std::isfinite(dt) || dt <= 0.0f) {
            tc::Log::error("[FEMPhysicsWorldComponent] received invalid fixed dt=%g", static_cast<double>(dt));
            initialized_ = false;
            return;
        }
        if (!runtime_topology_enabled()) {
            tc::Log::warn("[FEMPhysicsWorldComponent] active components or world membership changed; "
                          "rebuild the physics world before continuing");
            invalidate_simulation();
            return;
        }
        for (const FEMArticulationComponent* articulation : articulations_) {
            ArticulationComponent* current_owner = articulation != nullptr
                                                       ? articulation->entity().get_component<ArticulationComponent>()
                                                       : nullptr;
            if (articulation != nullptr && articulation->articulation_owner_ != nullptr &&
                (current_owner != articulation->articulation_owner_ ||
                 current_owner->articulation() != articulation->articulation())) {
                tc::Log::error("[FEMPhysicsWorldComponent] ArticulationComponent on "
                               "'%s' was rebuilt while its FEM model was active; rebuild "
                               "the physics world before continuing",
                               articulation->entity().name());
                initialized_ = false;
                return;
            }
        }
        step_simulation(static_cast<double>(dt));
    }

    void FEMPhysicsWorldComponent::on_destroy() {
        shutdown_simulation();
        CxxComponent::on_destroy();
    }

    void FEMPhysicsWorldComponent::on_removed() {
        shutdown_simulation();
        CxxComponent::on_removed();
    }

    bool FEMPhysicsWorldComponent::rebuild_simulation() {
        invalidate_simulation();
        simulated_time_ = 0.0;
        initial_total_energy_ = 0.0;
        successful_steps_ = 0;
        motor_work_ = 0.0;

        Entity owner = entity();
        if (!owner.valid()) {
            tc::Log::error("[FEMPhysicsWorldComponent] owner entity is invalid");
            return false;
        }
        TcSceneRef scene = owner.scene();
        if (!scene.valid()) {
            tc::Log::error("[FEMPhysicsWorldComponent] owner scene is invalid");
            return false;
        }
        if (!std::isfinite(contact_friction_coefficient) || contact_friction_coefficient < 0.0) {
            tc::Log::error("[FEMPhysicsWorldComponent] invalid contact friction "
                           "coefficient=%g",
                           contact_friction_coefficient);
            return false;
        }
        backend_ = physics_world::acquire_world_backend(backend_id);
        if (!backend_) {
            tc::Log::error("[FEMPhysicsWorldComponent] physics backend '%s' is unavailable", backend_id.c_str());
            return false;
        }
        active_backend_id_ = backend_id;
        if (!configure_backend()) {
            invalidate_simulation();
            return false;
        }

        std::vector<FEMRigidBodyComponent*> discovered_bodies;
        const std::vector<Entity> entities = scene.get_all_entities();
        if (!configure_world_scope(entities)) {
            invalidate_simulation();
            return false;
        }
        for (Entity candidate : entities) {
            if (!owns_entity(candidate)) {
                continue;
            }
            if (auto* body = candidate.get_component<FEMRigidBodyComponent>(); body != nullptr && body->enabled()) {
                discovered_bodies.push_back(body);
            }
            if (auto* articulation = candidate.get_component<FEMArticulationComponent>();
                articulation != nullptr && articulation->enabled()) {
                articulations_.push_back(articulation);
            }
            if (auto* joint = candidate.get_component<FEMFixedJointComponent>(); joint != nullptr && joint->enabled()) {
                fixed_joints_.push_back(joint);
            }
            if (auto* joint = candidate.get_component<FEMRevoluteJointComponent>();
                joint != nullptr && joint->enabled()) {
                revolute_joints_.push_back(joint);
            }
        }
        if (discovered_bodies.empty() && articulations_.empty()) {
            tc::Log::error("[FEMPhysicsWorldComponent] scene contains no FEM bodies or "
                           "articulations");
            invalidate_simulation();
            return false;
        }
        for (FEMArticulationComponent* articulation : articulations_) {
            if (!register_articulation(*articulation)) {
                invalidate_simulation();
                return false;
            }
        }
        for (FEMRigidBodyComponent* body : discovered_bodies) {
            if (body->world_ == nullptr && !register_body(*body)) {
                invalidate_simulation();
                return false;
            }
            if (body->world_ != this) {
                tc::Log::error("[FEMPhysicsWorldComponent] body '%s' belongs to another "
                               "dynamics world",
                               body->entity().name());
                invalidate_simulation();
                return false;
            }
        }
        for (FEMFixedJointComponent* joint : fixed_joints_) {
            if (!register_fixed_joint(*joint)) {
                invalidate_simulation();
                return false;
            }
        }
        for (FEMRevoluteJointComponent* joint : revolute_joints_) {
            if (!register_revolute_joint(*joint)) {
                invalidate_simulation();
                return false;
            }
        }
        capture_initial_model();
        if (!backend_->finalize(initial_model_ ? &*initial_model_ : nullptr, model_compilation_diagnostic())) {
            invalidate_simulation();
            return false;
        }
        initial_total_energy_ = total_energy();
        return true;
    }

    bool FEMPhysicsWorldComponent::configure_backend() {
        if (active_backend_id_ == "mujoco") {
            const std::array<physics_world::BackendOption, 5> options{{
                {"contact_friction_coefficient", contact_friction_coefficient},
                {"adjacent_unit_collision_enabled", adjacent_unit_collision_enabled},
                {"contact_time_constant", mujoco_contact_time_constant},
                {"contact_damping_ratio", mujoco_contact_damping_ratio},
                {"noslip_iterations", mujoco_noslip_iterations},
            }};
            return backend_->configure(options);
        }
        if (active_backend_id_ != default_backend_id) {
            return true;
        }
        // Compatibility with the existing serialized QOpt scene fields.
        const std::array<physics_world::BackendOption, 2> options{{
            {"contact_friction_cone_facets", contact_friction_cone_facets},
            {"experimental_single_pass_contacts", experimental_single_pass_contacts},
        }};
        return backend_->configure(options);
    }

    bool FEMPhysicsWorldComponent::register_body(FEMRigidBodyComponent& component) {
        Entity body_entity = component.entity();
        const std::optional<Pose3> pose = body_entity.transform().try_rigid_pose();
        if (!pose.has_value()) {
            tc::Log::error("[FEMPhysicsWorldComponent] body '%s' requires a "
                           "rigid world transform",
                           body_entity.name());
            return false;
        }
        SpatialInertia3 inertia;
        inertia.mass = component.mass;
        inertia.principal_moments = vec3(component.inertia_diagonal);
        inertia.inertia_frame = Pose3::identity();
        component.body_ = backend_->add_body(inertia, {*pose, Screw3::zero()}, vec3(gravity),
                                            body_entity.name() ? body_entity.name() : "body");
        if (!component.body_) {
            return false;
        }
        component.world_ = this;
        bodies_.push_back(&component);
        return true;
    }

    bool FEMPhysicsWorldComponent::register_fixed_joint(FEMFixedJointComponent& component) {
        const TcSceneRef scene = entity().scene();
        FEMRigidBodyComponent* body = find_body_component(scene, component.body_entity_name, "FEMFixedJointComponent");
        if (body == nullptr || body->world_ != this || !body->body_) {
            tc::Log::error("[FEMFixedJointComponent] body '%s' is not "
                           "registered in this world",
                           component.body_entity_name.c_str());
            return false;
        }
        const Vec3 world_anchor = component.entity().transform().global_position();
        const Vec3 local_anchor = body->entity().transform().transform_point_inverse(world_anchor);
        const Vec3 local_axis = vec3(component.joint_axis_in_body);
        if (local_axis.norm() <= 1.0e-10) {
            tc::Log::error("[FEMFixedJointComponent] joint axis is degenerate");
            return false;
        }
        const Vec3 world_axis = body->entity().transform().transform_direction(local_axis.normalized());
        if (!backend_->add_revolute_joint({body->body_, local_anchor, local_axis, {}, world_anchor, world_axis},
                                           component.entity().name() ? component.entity().name() : "fixed_joint")) {
            return false;
        }
        component.body_ = body->body_;
        component.world_ = this;
        return true;
    }

    bool FEMPhysicsWorldComponent::register_revolute_joint(FEMRevoluteJointComponent& component) {
        const TcSceneRef scene = entity().scene();
        FEMRigidBodyComponent* body_a =
            find_body_component(scene, component.body_a_entity_name, "FEMRevoluteJointComponent");
        FEMRigidBodyComponent* body_b =
            find_body_component(scene, component.body_b_entity_name, "FEMRevoluteJointComponent");
        if (body_a == nullptr || body_b == nullptr || body_a->world_ != this || body_b->world_ != this ||
            !body_a->body_ || !body_b->body_) {
            tc::Log::error("[FEMRevoluteJointComponent] both bodies must be "
                           "registered in this world");
            return false;
        }
        const Vec3 local_anchor_a = vec3(component.joint_offset_in_body_a);
        const Vec3 world_anchor = body_a->entity().transform().transform_point(local_anchor_a);
        const Vec3 local_anchor_b = body_b->entity().transform().transform_point_inverse(world_anchor);
        const Vec3 local_axis_a = vec3(component.joint_axis_in_body_a);
        if (local_axis_a.norm() <= 1.0e-10) {
            tc::Log::error("[FEMRevoluteJointComponent] joint axis is degenerate");
            return false;
        }
        const Vec3 world_axis = body_a->entity().transform().transform_direction(local_axis_a.normalized());
        const Vec3 local_axis_b = body_b->entity().transform().transform_direction_inverse(world_axis);
        if (!backend_->add_revolute_joint(
                {body_a->body_, local_anchor_a, local_axis_a, body_b->body_, local_anchor_b, local_axis_b},
                component.entity().name() ? component.entity().name() : "revolute_joint")) {
            return false;
        }
        component.body_a_ = body_a->body_;
        component.body_b_ = body_b->body_;
        component.world_ = this;
        return true;
    }

    bool FEMPhysicsWorldComponent::register_articulation(FEMArticulationComponent& component) {
        FEMArticulationSceneCompilation compiled = compile_fem_articulation_scene(component.entity());
        if (!compiled.ok()) {
            tc::Log::error("[FEMArticulationComponent] compilation failed at '%s': %s",
                           compiled.diagnostic_entity.c_str(),
                           fem_articulation_scene_diagnostic_name(compiled.diagnostic).data());
            return false;
        }
        if (compiled.base_body != nullptr) {
            if (!owns_entity(compiled.base_entity)) {
                tc::Log::error("[FEMArticulationComponent] base body '%s' belongs to another physics world",
                               compiled.base_entity.name());
                return false;
            }
            if (compiled.base_body->world_ != nullptr) {
                tc::Log::error("[FEMArticulationComponent] base body '%s' belongs to "
                               "more than one dynamics model",
                               compiled.base_entity.name());
                return false;
            }
            if (compiled.base_body->linear_damping != 0.0 || compiled.base_body->angular_damping != 0.0) {
                tc::Log::error("[FEMArticulationComponent] base body '%s' uses damping, "
                               "which is not yet projected into reduced coordinates",
                               compiled.base_entity.name());
                return false;
            }
        }
        for (const FEMArticulationSceneBinding& binding : compiled.bindings) {
            if (!owns_entity(binding.joint_entity) ||
                (binding.body != nullptr && !owns_entity(binding.body_entity))) {
                tc::Log::error("[FEMArticulationComponent] articulation '%s' crosses a physics world boundary at '%s'",
                               component.entity().name(), binding.joint_entity.name());
                return false;
            }
            if (binding.body != nullptr && binding.body->world_ != nullptr) {
                tc::Log::error("[FEMArticulationComponent] body '%s' belongs to more than "
                               "one dynamics model",
                               binding.body_entity.name());
                return false;
            }
            if (binding.body != nullptr &&
                (binding.body->linear_damping != 0.0 || binding.body->angular_damping != 0.0)) {
                tc::Log::error("[FEMArticulationComponent] body '%s' uses damping, which "
                               "is not yet projected into reduced coordinates",
                               binding.body_entity.name());
                return false;
            }
        }

        auto articulation = std::move(compiled.borrowed_articulation);
        if (articulation == nullptr && compiled.floating_base.has_value()) {
            articulation = std::make_shared<robotics::Articulation3D>(
                std::move(*compiled.floating_base),
                std::move(compiled.units),
                std::move(compiled.state),
                component.entity().name() ? component.entity().name() : "articulation");
        } else if (articulation == nullptr) {
            articulation = std::make_shared<robotics::Articulation3D>(
                std::move(compiled.units),
                std::move(compiled.state),
                component.entity().name() ? component.entity().name() : "articulation");
        }
        if (articulation == nullptr || articulation->diagnostic() != robotics::Articulation3DDiagnostic::None) {
            tc::Log::error("[FEMArticulationComponent] reduced model is invalid: %s",
                           robotics::articulation3d_diagnostic_name(
                               articulation != nullptr ? articulation->diagnostic()
                                                       : robotics::Articulation3DDiagnostic::InvalidState)
                               .data());
            return false;
        }

        std::vector<FEMWorldActuatorModel> actuators;
        const std::size_t joint_dof_offset = articulation->has_floating_base() ? 6U : 0U;
        for (std::size_t joint_index = 0; joint_index < compiled.bindings.size(); ++joint_index) {
            const FEMArticulationSceneBinding& binding = compiled.bindings[joint_index];
            FEMArticulationMotorComponent* motor = binding.motor;
            FEMJointServoComponent* servo = binding.servo;
            if (servo != nullptr && servo->enabled() && (motor == nullptr || !motor->enabled())) {
                tc::Log::error("[FEMJointServoComponent] servo on '%s' requires an "
                               "enabled FEMArticulationMotorComponent",
                               binding.joint_entity.name());
                return false;
            }
            if (motor == nullptr || !motor->enabled()) {
                continue;
            }
            if (!std::isfinite(motor->commanded_effort) || !std::isfinite(motor->maximum_effort) ||
                motor->maximum_effort < 0.0) {
                tc::Log::error("[FEMArticulationMotorComponent] invalid settings on '%s'", binding.joint_entity.name());
                return false;
            }
            if (motor->world_ != nullptr) {
                tc::Log::error("[FEMArticulationMotorComponent] motor on '%s' belongs to "
                               "another world",
                               binding.joint_entity.name());
                return false;
            }
            if (servo != nullptr && servo->enabled() &&
                (!std::isfinite(servo->target_coordinate) || !std::isfinite(servo->target_velocity) ||
                 !std::isfinite(servo->position_gain) || servo->position_gain < 0.0 ||
                 !std::isfinite(servo->integral_gain) || servo->integral_gain < 0.0 ||
                 !std::isfinite(servo->maximum_integral_effort) || servo->maximum_integral_effort < 0.0 ||
                 !std::isfinite(servo->velocity_gain) || servo->velocity_gain < 0.0 ||
                 !std::isfinite(servo->feed_forward_effort) || servo->world_ != nullptr)) {
                tc::Log::error("[FEMJointServoComponent] invalid settings or ownership "
                               "on '%s'",
                               binding.joint_entity.name());
                return false;
            }
            actuators.push_back({
                .joint_index = joint_index,
                .effort_limit = motor->maximum_effort,
                .diagnostic_name = binding.joint_entity.name(),
            });
        }

        const auto backend_articulation = backend_->add_articulation(
            *articulation, actuators, vec3(gravity),
            component.entity().name() ? component.entity().name() : "articulation");
        if (!backend_articulation) {
            // Release any partially installed contributions before the borrowed
            // articulation goes out of scope.
            invalidate_simulation();
            return false;
        }
        component.articulation_owner_ = compiled.articulation_owner;
        component.articulation_ = std::move(articulation);
        component.backend_articulation_ = backend_articulation;
        component.world_ = this;
        component.base_body_ = compiled.base_body;
        if (component.base_body_ != nullptr) {
            component.base_body_->world_ = this;
            component.base_body_->articulation_ = component.articulation();
            component.base_body_->backend_articulation_ = backend_articulation;
            component.base_body_->articulation_unit_index_ = robotics::articulation_root_frame;
            component.base_body_->articulation_base_ = true;
        }
        component.bodies_.reserve(compiled.bindings.size());
        component.joint_entities_.reserve(compiled.bindings.size());
        component.joint_coordinate_scales_.reserve(compiled.bindings.size());
        component.motors_.reserve(compiled.bindings.size());
        component.servos_.reserve(compiled.bindings.size());
        std::size_t motor_channel = 0;
        for (std::size_t joint_index = 0; joint_index < compiled.bindings.size(); ++joint_index) {
            const FEMArticulationSceneBinding& binding = compiled.bindings[joint_index];
            component.bodies_.push_back(binding.body);
            component.joint_entities_.push_back(binding.joint_entity);
            component.joint_coordinate_scales_.push_back(binding.coordinate_scale);
            if (binding.body != nullptr) {
                binding.body->world_ = this;
                binding.body->articulation_ = component.articulation();
                binding.body->backend_articulation_ = backend_articulation;
                binding.body->articulation_unit_index_ = joint_index;
                binding.body->articulation_base_ = false;
            }
            if (binding.motor != nullptr && binding.motor->enabled()) {
                binding.motor->world_ = this;
                binding.motor->articulation_ = component.articulation();
                binding.motor->backend_articulation_ = backend_articulation;
                binding.motor->dof_index_ = joint_dof_offset + joint_index;
                binding.motor->joint_index_ = joint_index;
                binding.motor->channel_index_ = motor_channel++;
                component.motors_.push_back(binding.motor);
            }
            if (binding.servo != nullptr && binding.servo->enabled()) {
                binding.servo->world_ = this;
                binding.servo->joint_entity_ = binding.joint_entity;
                binding.servo->motor_component_ = binding.motor;
                binding.servo->articulation_ = component.articulation();
                binding.servo->dof_index_ = joint_index;
                binding.servo->coordinate_scale_ = binding.coordinate_scale;
                binding.servo->position_effort_ = 0.0;
                binding.servo->velocity_effort_ = 0.0;
                binding.servo->integral_effort_ = 0.0;
                binding.servo->commanded_effort_ = 0.0;
                component.servos_.push_back(binding.servo);
            }
        }
        return true;
    }

    void FEMPhysicsWorldComponent::synchronize_articulations(double dt) {
        for (FEMArticulationComponent* component : articulations_) {
            if (component == nullptr || component->articulation_ == nullptr) {
                continue;
            }
            const robotics::Articulation3DState& state = component->articulation_->state();
            // Exclude gameplay velocity changes between fixed updates from
            // the measured acceleration used to estimate external loading.
            for (auto* servo : component->servos_) {
                const double velocity = state.velocities[servo->dof_index_];
                servo->previous_acceleration_ = (velocity - servo->step_start_velocity_) / dt;
            }
            if (component->base_body_ != nullptr) {
                const auto& base = component->articulation_->floating_base();
                if (!base.has_value()) {
                    tc::Log::error("[FEMArticulationComponent] base body binding has no "
                                   "floating-base state");
                    initialized_ = false;
                    return;
                }
                component->base_body_->entity().transform().set_global_pose(base->pose_world);
            }
            if (state.coordinates.size() != component->joint_entities_.size()) {
                tc::Log::error("[FEMArticulationComponent] runtime binding size mismatch");
                initialized_ = false;
                return;
            }
            if (component->joint_coordinate_scales_.size() != component->joint_entities_.size()) {
                tc::Log::error("[FEMArticulationComponent] coordinate scale "
                               "binding size mismatch");
                initialized_ = false;
                return;
            }
            for (std::size_t index = 0; index < component->joint_entities_.size(); ++index) {
                Entity joint_entity = component->joint_entities_[index];
                KinematicUnitComponent* joint =
                    joint_entity.valid() ? joint_entity.get_component<KinematicUnitComponent>() : nullptr;
                if (joint == nullptr) {
                    tc::Log::error("[FEMArticulationComponent] joint binding was "
                                   "destroyed during simulation");
                    initialized_ = false;
                    return;
                }
                const double coordinate_scale = component->joint_coordinate_scales_[index];
                if (!std::isfinite(coordinate_scale) || coordinate_scale <= 0.0) {
                    tc::Log::error("[FEMArticulationComponent] invalid "
                                   "coordinate scale binding");
                    initialized_ = false;
                    return;
                }
                joint->set_coordinate(state.coordinates[index] / coordinate_scale);
            }
        }
    }

    bool FEMPhysicsWorldComponent::update_servo_commands(FEMArticulationComponent& component, double dt) {
        const auto& articulation = *component.articulation_;
        const auto& state = articulation.state();
        std::vector<robotics::ServoChannel3D> channels;
        channels.reserve(component.motors_.size());
        std::vector<robotics::ServoObservation3D> previous;
        previous.reserve(component.motors_.size());
        for (const auto* motor : component.motors_) {
            if (motor == nullptr || !motor->initialized()) {
                tc::Log::error("[FEMJointServoComponent] invalid motor binding");
                return false;
            }
            // Direct drives contribute to the acceleration of the servo axes.
            channels.push_back({motor->dof_index_, motor->enabled() ? motor->commanded_effort : 0.0,
                                0.0, motor->maximum_effort});
            if (successful_steps_ != 0) {
                previous.push_back({motor->applied_effort(), 0.0});
            }
        }

        std::vector<double> integral(channels.size());
        for (auto* servo : component.servos_) {
            if (servo == nullptr || servo->motor_component_ == nullptr ||
                servo->dof_index_ >= state.coordinates.size() || servo->dof_index_ >= state.velocities.size() ||
                !std::isfinite(servo->coordinate_scale_) || servo->coordinate_scale_ <= 0.0) {
                tc::Log::error("[FEMJointServoComponent] invalid runtime binding or coordinate scale");
                return false;
            }
            const auto* motor = servo->motor_component_;
            const std::size_t channel = motor->channel_index_;
            auto& drive = channels[channel];
            servo->step_start_velocity_ = state.velocities[servo->dof_index_];
            if (!previous.empty()) {
                previous[channel].acceleration = servo->previous_acceleration_;
            }
            if (!servo->enabled() || !motor->enabled()) {
                drive.effort = 0.0;
                servo->position_effort_ = 0.0;
                servo->velocity_effort_ = 0.0;
                continue;
            }

            const double error =
                servo->target_coordinate * servo->coordinate_scale_ - state.coordinates[servo->dof_index_];
            const double velocity = servo->step_start_velocity_;
            servo->position_effort_ = servo->position_control_enabled ? servo->position_gain * error : 0.0;
            servo->velocity_effort_ =
                servo->velocity_gain * (servo->target_velocity * servo->coordinate_scale_ - velocity);
            if (servo->position_control_enabled && servo->integral_control_enabled && servo->integral_gain != 0.0) {
                integral[channel] = std::clamp(servo->integral_effort_ + servo->integral_gain * error * dt,
                                               -servo->maximum_integral_effort, servo->maximum_integral_effort);
            } else {
                servo->integral_effort_ = 0.0;
            }
            drive.effort = servo->position_effort_ + servo->velocity_effort_ + servo->feed_forward_effort +
                           integral[channel];
            drive.velocity_gain = servo->velocity_gain;
        }

        std::vector<double> commands;
        // Test windup against the predicted, pre-limit command. Rejecting an
        // increment can change saturation on another joint. Each retry freezes
        // at least one more integrator for the rest of this fixed step.
        bool retry;
        do {
            if (!robotics::predict_servo_efforts(
                    articulation, component.gravity_world(), dt, channels, commands, previous)) {
                tc::Log::error("[FEMJointServoComponent] failed to predict motor efforts");
                return false;
            }
            retry = false;
            for (auto* servo : component.servos_) {
                const auto index = servo->motor_component_->channel_index_;
                const double change = integral[index] - servo->integral_effort_;
                const double limit = channels[index].effort_limit;
                if ((commands[index] > limit && change > 0) || (commands[index] < -limit && change < 0)) {
                    channels[index].effort -= change;
                    integral[index] = servo->integral_effort_;
                    retry = true;
                }
            }
        } while (retry);

        for (auto* servo : component.servos_) {
            auto* motor = servo->motor_component_;
            const std::size_t index = motor->channel_index_;
            servo->velocity_effort_ += commands[index] - channels[index].effort;
            servo->integral_effort_ = integral[index];
            servo->commanded_effort_ = commands[index];
            motor->commanded_effort = commands[index];
        }
        return true;
    }

    bool FEMPhysicsWorldComponent::update_motor_commands(double dt) {
        for (FEMArticulationComponent* component : articulations_) {
            if (component == nullptr || component->articulation_ == nullptr) {
                continue;
            }
            if (!component->servos_.empty() && !update_servo_commands(*component, dt)) {
                return false;
            }
            for (FEMArticulationMotorComponent* motor : component->motors_) {
                if (motor == nullptr || !motor->initialized() || !std::isfinite(motor->commanded_effort) ||
                    !std::isfinite(motor->maximum_effort) || motor->maximum_effort < 0.0 ||
                    !backend_->set_actuator_command(component->backend_articulation_, motor->channel_index_,
                                                    motor->enabled() ? motor->commanded_effort : 0.0,
                                                    motor->maximum_effort)) {
                    tc::Log::error("[FEMArticulationMotorComponent] failed to update "
                                   "motor command");
                    return false;
                }
            }
        }
        return true;
    }

    void FEMPhysicsWorldComponent::step_simulation(double dt) {
        std::vector<Screw3> wrenches_world(bodies_.size());
        const auto body_index = [this](physics_world::BodyId id) {
            for (std::size_t index = 0; index < bodies_.size(); ++index) {
                if (bodies_[index]->body_ == id) {
                    return index;
                }
            }
            return bodies_.size();
        };
        const auto velocity_at_origin_world = [this](physics_world::BodyId body) {
            const auto state = backend_->body_state(body);
            return state.velocity_local.rotated_by(state.pose.ang);
        };
        for (std::size_t index = 0; index < bodies_.size(); ++index) {
            FEMRigidBodyComponent* body = bodies_[index];
            if (!body->body_) {
                continue;
            }
            const Screw3 velocity_world = velocity_at_origin_world(body->body_);
            wrenches_world[index] -= {
                velocity_world.ang * body->angular_damping,
                velocity_world.lin * body->linear_damping,
            };
        }
        for (FEMFixedJointComponent* joint : fixed_joints_) {
            const std::size_t index = body_index(joint->body_);
            if (index == bodies_.size()) {
                continue;
            }
            const Screw3 velocity_world = velocity_at_origin_world(joint->body_);
            wrenches_world[index] -= {
                velocity_world.ang * joint->damping,
                Vec3::zero(),
            };
        }
        for (FEMRevoluteJointComponent* joint : revolute_joints_) {
            const std::size_t index_a = body_index(joint->body_a_);
            const std::size_t index_b = body_index(joint->body_b_);
            if (index_a == bodies_.size() || index_b == bodies_.size()) {
                continue;
            }
            const Screw3 relative_velocity_world =
                velocity_at_origin_world(joint->body_a_) - velocity_at_origin_world(joint->body_b_);
            const Screw3 damping_wrench{
                relative_velocity_world.ang * joint->damping,
                Vec3::zero(),
            };
            wrenches_world[index_a] -= damping_wrench;
            wrenches_world[index_b] += damping_wrench;
        }
        for (std::size_t index = 0; index < bodies_.size(); ++index) {
            backend_->set_body_wrench(bodies_[index]->body_, wrenches_world[index]);
        }

        if (!configure_backend() || !update_motor_commands(dt) ||
            (backend_->uses_scene_contacts() && !refresh_contacts()) || !backend_->step(dt)) {
            initialized_ = false;
            return;
        }

        for (FEMRigidBodyComponent* body : bodies_) {
            body->entity().transform().set_global_pose(backend_->body_state(body->body_).pose);
        }
        synchronize_articulations(dt);
        if (!initialized_) {
            return;
        }
        motor_work_ += motor_power() * dt;
        simulated_time_ += dt;
        ++successful_steps_;
    }

} // namespace termin

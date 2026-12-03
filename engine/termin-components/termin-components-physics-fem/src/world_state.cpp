#include <termin/physics_fem/components.hpp>

#include <termin/robotics/articulation3d.hpp>

#include <algorithm>
#include <cmath>

#include <components/kinematic_unit_component.hpp>

namespace termin {
    FEMPhysicsTelemetry FEMPhysicsWorldComponent::telemetry() const noexcept {
        const auto contacts = backend_ ? backend_->contact_summary() : physics_world::ContactSummary{};
        return {
            .initialized = initialized_,
            .simulated_time = simulated_time_,
            .successful_steps = successful_steps_,
            .body_count =
                [this]() {
                    std::size_t result = bodies_.size();
                    for (const FEMArticulationComponent* articulation : articulations_) {
                        if (articulation != nullptr) {
                            result += articulation->unit_count();
                            result += articulation->base_body_ != nullptr ? 1U : 0U;
                        }
                    }
                    return result;
                }(),
            .joint_count = fixed_joints_.size() + revolute_joints_.size(),
            .articulation_count = articulations_.size(),
            .reduced_dof_count =
                [this]() {
                    std::size_t result = 0;
                    for (const FEMArticulationComponent* articulation : articulations_) {
                        result += articulation != nullptr && articulation->articulation_ != nullptr
                                      ? articulation->articulation_->dof_count()
                                      : 0;
                    }
                    return result;
                }(),
            .motor_count =
                [this]() {
                    std::size_t result = 0;
                    for (const FEMArticulationComponent* articulation : articulations_) {
                        result += articulation != nullptr ? articulation->motors_.size() : 0;
                    }
                    return result;
                }(),
            .saturated_motor_count =
                [this]() {
                    std::size_t result = 0;
                    for (const FEMArticulationComponent* articulation : articulations_) {
                        if (articulation == nullptr) {
                            continue;
                        }
                        for (const FEMArticulationMotorComponent* motor : articulation->motors_) {
                            result += motor != nullptr && motor->saturated() ? 1U : 0U;
                        }
                    }
                    return result;
                }(),
            .contact_count = contacts.count,
            .active_contact_count = contacts.active_count,
            .sliding_contact_count = contacts.sliding_count,
            .cached_contact_count = contacts.cached_count,
            .warm_started_contact_count = contacts.warm_started_count,
            .minimum_contact_gap = contacts.minimum_gap,
            .normal_impulse_sum = contacts.normal_impulse_sum,
            .normal_reaction_sum = contacts.normal_reaction_sum,
            .normal_reaction_linf = contacts.normal_reaction_linf,
            .tangent_impulse_sum = contacts.tangent_impulse_sum,
            .tangent_speed_linf = contacts.tangent_speed_linf,
            .friction_capacity_sum = contacts.friction_capacity_sum,
            .friction_work = contacts.friction_work,
            .motor_effort_linf =
                [this]() {
                    double result = 0.0;
                    for (const FEMArticulationComponent* articulation : articulations_) {
                        if (articulation == nullptr) {
                            continue;
                        }
                        for (const FEMArticulationMotorComponent* motor : articulation->motors_) {
                            if (motor != nullptr) {
                                result = std::max(result, std::abs(motor->applied_effort()));
                            }
                        }
                    }
                    return result;
                }(),
            .motor_power = motor_power(),
            .motor_work = motor_work_,
            .initial_total_energy = initial_total_energy_,
            .total_energy = total_energy(),
        };
    }

    double FEMPhysicsWorldComponent::motor_power() const noexcept {
        double result = 0.0;
        for (const FEMArticulationComponent* articulation : articulations_) {
            if (articulation == nullptr) {
                continue;
            }
            for (const FEMArticulationMotorComponent* motor : articulation->motors_) {
                if (motor != nullptr) {
                    const double power = motor->power();
                    if (std::isfinite(power)) {
                        result += power;
                    }
                }
            }
        }
        return result;
    }

    double FEMPhysicsWorldComponent::total_energy() const noexcept {
        double result = 0.0;
        for (const FEMRigidBodyComponent* body : bodies_) {
            if (body != nullptr && body->body_) {
                result += backend_->body_energy(body->body_);
            }
        }
        for (const FEMArticulationComponent* articulation : articulations_) {
            if (articulation != nullptr && articulation->backend_articulation_) {
                result += articulation->total_energy();
            }
        }
        return result;
    }

    bool FEMPhysicsWorldComponent::runtime_topology_enabled() const noexcept {
        if (backend_id != active_backend_id_ || scope != active_scope_ || scope_has_dynamic_ancestor()) {
            return false;
        }
        for (const FEMRigidBodyComponent* body : bodies_) {
            if (body == nullptr || !body->enabled() || !owns_entity(body->entity())) {
                return false;
            }
        }
        for (const FEMFixedJointComponent* joint : fixed_joints_) {
            if (joint == nullptr || !joint->enabled() || !owns_entity(joint->entity())) {
                return false;
            }
        }
        for (const FEMRevoluteJointComponent* joint : revolute_joints_) {
            if (joint == nullptr || !joint->enabled() || !owns_entity(joint->entity())) {
                return false;
            }
        }
        for (const FEMArticulationComponent* articulation : articulations_) {
            if (articulation == nullptr || !articulation->enabled() || !owns_entity(articulation->entity()) ||
                (articulation->base_body_ != nullptr &&
                 (!articulation->base_body_->enabled() || !owns_entity(articulation->base_body_->entity())))) {
                return false;
            }
            for (const FEMRigidBodyComponent* body : articulation->bodies_) {
                // Direct ArticulationComponent units own their inertia and do
                // not require a neighboring FEMRigidBodyComponent.
                if (body != nullptr && (!body->enabled() || !owns_entity(body->entity()))) {
                    return false;
                }
            }
            for (Entity joint_entity : articulation->joint_entities_) {
                KinematicUnitComponent* joint =
                    joint_entity.valid() ? joint_entity.get_component<KinematicUnitComponent>() : nullptr;
                if (joint == nullptr || !joint->enabled() || !owns_entity(joint_entity)) {
                    return false;
                }
            }
        }
        return true;
    }

    void FEMPhysicsWorldComponent::invalidate_simulation() noexcept {
        initialized_ = false;
        // The backend borrows compiled articulation data. Destroy it before
        // invalidating the scene bindings and releasing their data.
        backend_.reset();
        clear_runtime_links();
    }

    void FEMPhysicsWorldComponent::shutdown_simulation() noexcept {
        invalidate_simulation();
        simulated_time_ = 0.0;
        initial_total_energy_ = 0.0;
        successful_steps_ = 0;
        motor_work_ = 0.0;
        warned_contact_colliders_.clear();
    }

    void FEMPhysicsWorldComponent::clear_runtime_links() {
        for (FEMRigidBodyComponent* body : bodies_) {
            if (body != nullptr && body->world_ == this) {
                body->world_ = nullptr;
                body->body_ = {};
                body->articulation_ = nullptr;
                body->backend_articulation_ = {};
                body->articulation_unit_index_ = robotics::articulation_root_frame;
                body->articulation_base_ = false;
            }
        }
        for (FEMFixedJointComponent* joint : fixed_joints_) {
            if (joint != nullptr && joint->world_ == this) {
                joint->world_ = nullptr;
                joint->body_ = {};
            }
        }
        for (FEMRevoluteJointComponent* joint : revolute_joints_) {
            if (joint != nullptr && joint->world_ == this) {
                joint->world_ = nullptr;
                joint->body_a_ = {};
                joint->body_b_ = {};
            }
        }
        for (FEMArticulationComponent* articulation : articulations_) {
            if (articulation == nullptr || articulation->world_ != this) {
                continue;
            }
            if (articulation->base_body_ != nullptr && articulation->base_body_->world_ == this) {
                articulation->base_body_->world_ = nullptr;
                articulation->base_body_->body_ = {};
                articulation->base_body_->articulation_ = nullptr;
                articulation->base_body_->backend_articulation_ = {};
                articulation->base_body_->articulation_unit_index_ = robotics::articulation_root_frame;
                articulation->base_body_->articulation_base_ = false;
            }
            articulation->base_body_ = nullptr;
            for (FEMRigidBodyComponent* body : articulation->bodies_) {
                if (body != nullptr && body->world_ == this) {
                    body->world_ = nullptr;
                    body->body_ = {};
                    body->articulation_ = nullptr;
                    body->backend_articulation_ = {};
                    body->articulation_unit_index_ = robotics::articulation_root_frame;
                    body->articulation_base_ = false;
                }
            }
            articulation->bodies_.clear();
            articulation->joint_entities_.clear();
            articulation->joint_coordinate_scales_.clear();
            for (FEMArticulationMotorComponent* motor : articulation->motors_) {
                if (motor != nullptr && motor->world_ == this) {
                    motor->world_ = nullptr;
                    motor->articulation_ = nullptr;
                    motor->backend_articulation_ = {};
                }
            }
            articulation->motors_.clear();
            for (FEMJointServoComponent* servo : articulation->servos_) {
                if (servo != nullptr && servo->world_ == this) {
                    servo->world_ = nullptr;
                    servo->joint_entity_ = Entity();
                    servo->motor_component_ = nullptr;
                    servo->articulation_ = nullptr;
                    servo->position_effort_ = 0.0;
                    servo->velocity_effort_ = 0.0;
                    servo->integral_effort_ = 0.0;
                    servo->commanded_effort_ = 0.0;
                }
            }
            articulation->servos_.clear();
            articulation->backend_articulation_ = {};
            articulation->articulation_ = nullptr;
            articulation->articulation_owner_ = nullptr;
            articulation->world_ = nullptr;
        }
        bodies_.clear();
        fixed_joints_.clear();
        revolute_joints_.clear();
        articulations_.clear();
        active_backend_id_.clear();
        subtree_world_roots_.clear();
        has_scene_world_ = false;
        initial_model_.reset();
        initial_model_diagnostic_.clear();
        warned_contact_colliders_.clear();
    }

    void FEMPhysicsWorldComponent::detach(FEMArticulationComponent&) noexcept {
        invalidate_simulation();
    }

    void FEMPhysicsWorldComponent::detach(FEMArticulationMotorComponent& component) noexcept {
        (void)component;
        invalidate_simulation();
    }

    void FEMPhysicsWorldComponent::detach(FEMJointServoComponent& component) noexcept {
        (void)component;
        invalidate_simulation();
    }

    void FEMPhysicsWorldComponent::detach(FEMRigidBodyComponent& component) noexcept {
        (void)component;
        invalidate_simulation();
    }

    void FEMPhysicsWorldComponent::detach(FEMFixedJointComponent& component) noexcept {
        (void)component;
        invalidate_simulation();
    }

    void FEMPhysicsWorldComponent::detach(FEMRevoluteJointComponent& component) noexcept {
        (void)component;
        invalidate_simulation();
    }

} // namespace termin

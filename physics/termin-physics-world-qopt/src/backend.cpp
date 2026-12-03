#include <termin/physics_world_qopt/register.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include <tcbase/tc_log.hpp>
#include <termin/physics_qopt/articulation3d_motor.hpp>
#include <termin/physics_qopt/contact3d.hpp>
#include <termin/physics_qopt/multibody3d.hpp>
#include <termin/physics_world/backend.hpp>

namespace termin::physics_world_qopt {
    namespace {
        using namespace physics_world;
        using namespace physics_qopt;

        class QOptWorld final : public WorldBackend {
        public:
            bool configure(std::span<const BackendOption> options) override;
            BodyId add_body(const SpatialInertia3& inertia, BodyState initial, Vec3 gravity,
                            std::string_view name) override;
            bool add_revolute_joint(const RevoluteJoint& joint, std::string_view name) override;
            ArticulationId add_articulation(robotics::Articulation3D& kinematics,
                                           std::span<const ActuatorModel> actuators, Vec3 gravity,
                                           std::string_view name) override;
            bool finalize(const WorldModel*, std::string_view) override;

            BodyState body_state(BodyId body) const noexcept override;
            bool set_body_velocity(BodyId body, Screw3 velocity) noexcept override;
            bool set_base_velocity(ArticulationId articulation, Screw3 velocity) noexcept override;
            void set_body_wrench(BodyId body, Screw3 wrench) noexcept override;
            double body_energy(BodyId body) const noexcept override;
            double articulation_energy(ArticulationId articulation) const noexcept override;
            Vec3 articulation_gravity(ArticulationId articulation) const noexcept override;
            ActuatorState actuator_state(ArticulationId articulation, std::size_t channel) const noexcept override;
            bool set_actuator_command(ArticulationId articulation, std::size_t channel, double effort,
                                      std::optional<double> limit) noexcept override;

            bool uses_scene_contacts() const noexcept override { return true; }
            bool set_contacts(std::span<const Contact> contacts, std::vector<std::uint64_t> live_groups) override;
            ContactSummary contact_summary() const noexcept override;
            bool step(double dt) override;

        private:
            struct Body {
                RigidBody3DContribution* dynamics;
                ForceOnBody3DContribution* force;
            };

            struct Articulation {
                Articulation3DDynamicsContribution* dynamics;
                ArticulationMotorContribution* motor;
            };

            bool add(std::unique_ptr<DynamicsContribution> contribution);
            ContactEndpoint3D endpoint(const ContactPoint& point) const;

            Multibody3DSystem system_;
            std::vector<Body> bodies_;
            std::vector<Articulation> articulations_;
            ContactSet3DContribution* contacts_ = nullptr;
            int friction_cone_facets_ = 6;
            bool predicted_contacts_ = false;
            std::uint64_t successful_steps_ = 0;
        };

        bool QOptWorld::configure(std::span<const BackendOption> options) {
            int facets = friction_cone_facets_;
            bool predicted = predicted_contacts_;
            for (const auto& option : options) {
                if (option.name == "contact_friction_cone_facets") {
                    if (const auto* value = std::get_if<int>(&option.value); value != nullptr && *value >= 4 &&
                        *value % 2 == 0) {
                        facets = *value;
                        continue;
                    }
                } else if (option.name == "experimental_single_pass_contacts") {
                    if (const auto* value = std::get_if<bool>(&option.value)) {
                        predicted = *value;
                        continue;
                    }
                }
                tc::Log::error("[QOptWorld] invalid or unknown option '%.*s'",
                               static_cast<int>(option.name.size()), option.name.data());
                return false;
            }
            friction_cone_facets_ = facets;
            predicted_contacts_ = predicted;
            return true;
        }

        bool QOptWorld::add(std::unique_ptr<DynamicsContribution> contribution) {
            const auto result = system_.add_contribution(std::move(contribution));
            if (result != DynamicsSystemDiagnostic::None) {
                tc::Log::error("[QOptWorld] contribution registration failed: %s",
                               dynamics_system_diagnostic_name(result).data());
                return false;
            }
            return true;
        }

        BodyId QOptWorld::add_body(const SpatialInertia3& inertia, BodyState initial, Vec3 gravity,
                                  std::string_view name) {
            auto dynamics = std::make_unique<RigidBody3DContribution>(
                inertia, RigidBody3DState{initial.pose, initial.velocity_local}, gravity, name);
            if (dynamics->diagnostic() != Multibody3DDiagnostic::None) {
                tc::Log::error("[QOptWorld] body '%.*s' registration failed: %s",
                               static_cast<int>(name.size()), name.data(),
                               multibody3d_diagnostic_name(dynamics->diagnostic()).data());
                return {};
            }
            auto force = std::make_unique<ForceOnBody3DContribution>(*dynamics);
            const Body body{dynamics.get(), force.get()};
            if (!add(std::move(dynamics)) || !add(std::move(force))) {
                return {};
            }
            const BodyId id{bodies_.size()};
            bodies_.push_back(body);
            return id;
        }

        bool QOptWorld::add_revolute_joint(const RevoluteJoint& joint, std::string_view name) {
            const auto register_joint = [this, name](auto contribution) {
                if (contribution->diagnostic() != Multibody3DDiagnostic::None) {
                    tc::Log::error("[QOptWorld] revolute joint '%.*s' registration failed: %s",
                                   static_cast<int>(name.size()), name.data(),
                                   multibody3d_diagnostic_name(contribution->diagnostic()).data());
                    return false;
                }
                return add(std::move(contribution));
            };
            auto& first = *bodies_[joint.body_a.value].dynamics;
            if (joint.body_b) {
                return register_joint(std::make_unique<RevoluteJoint3DContribution>(
                    first, joint.anchor_a, joint.axis_a, *bodies_[joint.body_b.value].dynamics,
                    joint.anchor_b, joint.axis_b, name));
            }
            return register_joint(std::make_unique<FixedRevoluteJoint3DContribution>(
                first, joint.anchor_a, joint.axis_a, joint.anchor_b, joint.axis_b, name));
        }

        ArticulationId QOptWorld::add_articulation(robotics::Articulation3D& kinematics,
                                                 std::span<const ActuatorModel> actuators, Vec3 gravity,
                                                 std::string_view name) {
            auto dynamics = std::make_unique<Articulation3DDynamicsContribution>(kinematics, gravity, name);
            if (dynamics->diagnostic() != robotics::Articulation3DDiagnostic::None) {
                tc::Log::error("[QOptWorld] articulation '%.*s' registration failed: %s",
                               static_cast<int>(name.size()), name.data(),
                               robotics::articulation3d_diagnostic_name(dynamics->diagnostic()).data());
                return {};
            }
            std::unique_ptr<ArticulationMotorContribution> motor;
            if (!actuators.empty()) {
                const std::size_t dof_offset = kinematics.has_floating_base() ? 6U : 0U;
                std::vector<ArticulationMotorChannel> channels;
                channels.reserve(actuators.size());
                for (const auto& actuator : actuators) {
                    channels.push_back({dof_offset + actuator.joint_index, actuator.effort_limit,
                                        actuator.diagnostic_name});
                }
                motor = std::make_unique<ArticulationMotorContribution>(*dynamics, std::move(channels), name);
                if (motor->diagnostic() != ArticulationMotorDiagnostic::None) {
                    tc::Log::error("[QOptWorld] motor registration failed: %s",
                                   articulation_motor_diagnostic_name(motor->diagnostic()).data());
                    return {};
                }
            }
            const Articulation articulation{dynamics.get(), motor.get()};
            if (!add(std::move(dynamics)) || (motor != nullptr && !add(std::move(motor)))) {
                return {};
            }
            const ArticulationId id{articulations_.size()};
            articulations_.push_back(articulation);
            return id;
        }

        bool QOptWorld::finalize(const WorldModel*, std::string_view) {
            auto contacts = std::make_unique<ContactSet3DContribution>("scene_contacts");
            contacts_ = contacts.get();
            if (!add(std::move(contacts))) {
                contacts_ = nullptr;
                return false;
            }
            const auto diagnostic = system_.finalize();
            if (diagnostic != DynamicsSystemDiagnostic::None) {
                tc::Log::error("[QOptWorld] model finalize failed: %s",
                               dynamics_system_diagnostic_name(diagnostic).data());
                return false;
            }
            return true;
        }

        BodyState QOptWorld::body_state(BodyId body) const noexcept {
            const auto& state = bodies_[body.value].dynamics->state();
            return BodyState{state.pose, state.velocity_local};
        }

        bool QOptWorld::set_body_velocity(BodyId body, Screw3 velocity) noexcept {
            auto& contribution = *bodies_[body.value].dynamics;
            auto state = contribution.state();
            state.velocity_local = velocity;
            const auto diagnostic = contribution.set_state(state);
            if (diagnostic != Multibody3DDiagnostic::None) {
                tc::Log::error("[QOptWorld] rejected local velocity: %s",
                               multibody3d_diagnostic_name(diagnostic).data());
                return false;
            }
            return true;
        }

        bool QOptWorld::set_base_velocity(ArticulationId articulation, Screw3 velocity) noexcept {
            auto& dynamics = *articulations_[articulation.value].dynamics;
            const auto& base = dynamics.floating_base();
            if (!base) {
                tc::Log::error("[QOptWorld] floating-base binding has no base state");
                return false;
            }
            const auto diagnostic = dynamics.set_floating_base_state(base->pose_world, velocity);
            if (diagnostic != robotics::Articulation3DDiagnostic::None) {
                tc::Log::error("[QOptWorld] rejected floating-base local velocity: %s",
                               robotics::articulation3d_diagnostic_name(diagnostic).data());
                return false;
            }
            return true;
        }

        void QOptWorld::set_body_wrench(BodyId body, Screw3 wrench) noexcept {
            bodies_[body.value].force->set_wrench_at_body_origin_world(wrench);
        }

        double QOptWorld::body_energy(BodyId body) const noexcept {
            return bodies_[body.value].dynamics->total_energy();
        }

        double QOptWorld::articulation_energy(ArticulationId articulation) const noexcept {
            return articulations_[articulation.value].dynamics->total_energy();
        }

        Vec3 QOptWorld::articulation_gravity(ArticulationId articulation) const noexcept {
            return articulations_[articulation.value].dynamics->gravity_world();
        }

        ActuatorState QOptWorld::actuator_state(ArticulationId articulation, std::size_t channel) const noexcept {
            const auto& motor = *articulations_[articulation.value].motor;
            return {motor.channels()[channel].effort_limit, motor.applied_effort(channel), motor.saturated(channel)};
        }

        bool QOptWorld::set_actuator_command(ArticulationId articulation, std::size_t channel, double effort,
                                            std::optional<double> limit) noexcept {
            auto& motor = *articulations_[articulation.value].motor;
            if ((limit && motor.set_effort_limit(channel, *limit) != ArticulationMotorDiagnostic::None) ||
                motor.set_command(channel, effort) != ArticulationMotorDiagnostic::None) {
                tc::Log::error("[QOptWorld] motor rejected an effort command on channel %zu", channel);
                return false;
            }
            return true;
        }

        ContactEndpoint3D QOptWorld::endpoint(const ContactPoint& point) const {
            if (point.body) {
                auto& body = *bodies_[point.body.value].dynamics;
                return ContactEndpoint3D::rigid_body(body, body.state().pose.inverse_transform_point(point.position_world));
            }
            if (point.articulation) {
                auto& articulation = *articulations_[point.articulation.value].dynamics;
                if (point.unit == robotics::articulation_root_frame) {
                    const auto& pose = articulation.floating_base()->pose_world;
                    return ContactEndpoint3D::articulation_base(
                        articulation, pose.inverse_transform_point(point.position_world));
                }
                const auto& pose = articulation.unit_poses_world()[point.unit];
                return ContactEndpoint3D::articulation_unit(
                    articulation, point.unit, pose.inverse_transform_point(point.position_world));
            }
            return ContactEndpoint3D::static_world(point.position_world);
        }

        bool QOptWorld::set_contacts(std::span<const Contact> contacts, std::vector<std::uint64_t> live_groups) {
            std::vector<Contact3D> rows;
            rows.reserve(contacts.size());
            for (const auto& contact : contacts) {
                rows.push_back({
                    .key = contact.key,
                    .group_key = contact.group_key,
                    .endpoint_a = endpoint(contact.point_a),
                    .endpoint_b = endpoint(contact.point_b),
                    .normal_from_a_to_b_world = contact.normal_from_a_to_b_world,
                    .signed_gap = contact.signed_gap,
                    .friction_coefficient = contact.friction_coefficient,
                });
            }
            const auto result = contacts_->set_contacts(std::move(rows), std::move(live_groups));
            if (result != Contact3DDiagnostic::None) {
                tc::Log::error("[QOptWorld] scene contact conversion failed: %s",
                               contact3d_diagnostic_name(result).data());
                return false;
            }
            return true;
        }

        ContactSummary QOptWorld::contact_summary() const noexcept {
            if (contacts_ == nullptr) {
                return {};
            }
            const auto& contacts = contacts_->contacts();
            const auto& states = contacts_->states();
            ContactSummary result{
                .count = contacts.size(),
                .cached_count = contacts_->cached_contact_count(),
                .warm_started_count = contacts_->warm_started_contact_count(),
                .minimum_gap = states.empty() ? 0.0 : std::numeric_limits<double>::infinity(),
            };
            for (std::size_t index = 0; index < states.size(); ++index) {
                const auto& state = states[index];
                const double impulse = std::max(state.normal_impulse, 0.0);
                result.active_count += state.active ? 1U : 0U;
                result.sliding_count += state.sliding ? 1U : 0U;
                result.minimum_gap = std::min(result.minimum_gap, state.signed_gap);
                result.normal_impulse_sum += impulse;
                result.normal_reaction_sum += std::max(state.normal_reaction, 0.0);
                result.normal_reaction_linf = std::max(result.normal_reaction_linf, std::abs(state.normal_reaction));
                result.tangent_impulse_sum += state.tangent_impulse_world.norm();
                result.tangent_speed_linf = std::max(result.tangent_speed_linf, state.tangent_velocity_world.norm());
                if (index < contacts.size()) {
                    result.friction_capacity_sum += contacts[index].friction_coefficient * impulse;
                }
                result.friction_work += state.friction_work;
            }
            return result;
        }

        bool QOptWorld::step(double dt) {
            Multibody3DStepOptions options;
            options.time_step = dt;
            options.position_tolerance = 1.0e-8;
            options.velocity_tolerance = 1.0e-8;
            options.max_position_iterations = 8;
            options.friction_cone_facets = static_cast<std::size_t>(friction_cone_facets_);
            if (predicted_contacts_) {
                options.contact_step_scheme = ContactStepScheme::PredictedEndpoint;
            }
            const Multibody3DStepResult result = system_.step(options);
            if (result.status != QpStatus::Optimal ||
                result.diagnostic != DynamicsSystemDiagnostic::None) {
                tc::Log::error("[QOptWorld] step failed: status=%s "
                               "diagnostic=%s successful_steps=%llu contacts=%zu "
                               "position_error=%g position_iterations=%zu "
                               "position_qp_status=%s position_qp_diagnostic=%s "
                               "position_qp_iterations=%zu position_qp_active=%zu "
                               "position_qp_stationarity=%g position_qp_equality=%g "
                               "position_qp_inequality=%g position_qp_dual=%g "
                               "position_qp_complementarity=%g velocity_error=%g "
                               "velocity_qp_status=%s velocity_qp_diagnostic=%s "
                               "velocity_qp_iterations=%zu velocity_qp_active=%zu "
                               "velocity_qp_stationarity=%g velocity_qp_equality=%g "
                               "velocity_qp_inequality=%g velocity_qp_dual=%g "
                               "velocity_qp_complementarity=%g",
                               qp_status_name(result.status).data(),
                               dynamics_system_diagnostic_name(result.diagnostic).data(),
                               static_cast<unsigned long long>(successful_steps_),
                               result.unilateral_constraint_count,
                               result.position_constraint_linf,
                               result.position_iterations,
                               qp_status_name(result.position_projection.status).data(),
                               qp_diagnostic_name(result.position_projection.diagnostic).data(),
                               result.position_projection.iterations,
                               result.position_projection.active_set_size,
                               result.position_projection.stationarity_linf,
                               result.position_projection.equality_linf,
                               result.position_projection.inequality_linf,
                               result.position_projection.dual_linf,
                               result.position_projection.complementarity_linf,
                               result.velocity_constraint_linf,
                               qp_status_name(result.velocity_projection.status).data(),
                               qp_diagnostic_name(result.velocity_projection.diagnostic).data(),
                               result.velocity_projection.iterations,
                               result.velocity_projection.active_set_size,
                               result.velocity_projection.stationarity_linf,
                               result.velocity_projection.equality_linf,
                               result.velocity_projection.inequality_linf,
                               result.velocity_projection.dual_linf,
                               result.velocity_projection.complementarity_linf);
                return false;
            }
            ++successful_steps_;
            return true;
        }
    }

    bool register_backend() {
        static const bool registered = register_world_backend(backend_id, []() -> std::unique_ptr<WorldBackend> {
            return std::make_unique<QOptWorld>();
        });
        return registered;
    }
}

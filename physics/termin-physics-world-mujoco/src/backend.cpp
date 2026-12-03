#include <termin_modules/native_module_abi.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

#include <mujoco/mujoco.h>
#include <tcbase/tc_log.hpp>
#include <termin/physics_world/backend.hpp>
#include <termin/robotics/detail/articulation3d_access.hpp>

namespace termin::physics_world_mujoco {
    namespace {
        using namespace physics_world;
        using Readback = robotics::detail::Articulation3DMutableAccess;

        struct ContactSettings {
            double friction = 0.0;
            double time_constant = 0.02;
            double damping_ratio = 1.0;
            int noslip_iterations = 0;
            bool adjacent_collision = false;

            bool operator==(const ContactSettings&) const = default;
        };

        struct JointAddress {
            int position;
            int velocity;
        };

        struct Motor {
            std::size_t unit;
            double limit;
            double command = 0.0;
            double applied = 0.0;
            bool saturated = false;
        };

        bool error(const char* message) {
            tc::Log::error("[MuJoCoWorld] %s", message);
            return false;
        }

        void store(double* target, Vec3 value) {
            target[0] = value.x;
            target[1] = value.y;
            target[2] = value.z;
        }

        void store(double* target, Quat value) {
            target[0] = value.w;
            target[1] = value.x;
            target[2] = value.y;
            target[3] = value.z;
        }

        Vec3 load_vec(const double* value) {
            return {value[0], value[1], value[2]};
        }

        Quat load_quat(const double* value) {
            return Quat{value[1], value[2], value[3], value[0]};
        }

        void set_inertia(mjsBody& body, const SpatialInertia3& inertia) {
            body.mass = inertia.mass;
            store(body.ipos, inertia.inertia_frame.lin);
            store(body.iquat, inertia.inertia_frame.ang);
            store(body.inertia, inertia.principal_moments);
            body.explicitinertial = true;
        }

        std::string joint_name(std::size_t unit) {
            return "joint_" + std::to_string(unit);
        }

        bool set_joint(mjsJoint& joint, const robotics::ArticulationUnit3D& unit) {
            const Screw3& twist = unit.motion_twist_at_unit;
            constexpr double tolerance = 1.0e-8;
            const double angular = twist.ang.norm();
            if (std::abs(angular - 1.0) < tolerance && std::abs(twist.ang.dot(twist.lin)) < tolerance) {
                joint.type = mjJNT_HINGE;
                store(joint.axis, twist.ang);
                // v = -axis × anchor for a hinge whose anchor is off-center.
                store(joint.pos, twist.ang.cross(twist.lin) / (angular * angular));
            } else if (angular < tolerance && std::abs(twist.lin.norm() - 1.0) < tolerance) {
                joint.type = mjJNT_SLIDE;
                store(joint.axis, twist.lin);
            } else {
                tc::Log::error("[MuJoCoWorld] unsupported joint screw on '%s'", unit.diagnostic_name.c_str());
                return false;
            }

            const auto& [minimum, maximum] = unit.limits;
            if (minimum || maximum) {
                if (!minimum || !maximum || *minimum >= *maximum) {
                    tc::Log::error("[MuJoCoWorld] joint '%s' needs two distinct limits",
                                   unit.diagnostic_name.c_str());
                    return false;
                }
                joint.limited = mjLIMITED_TRUE;
                joint.range[0] = *minimum;
                joint.range[1] = *maximum;
            }
            return true;
        }

        void set_solver_options(mjOption& options, const ContactSettings& settings) {
            options.noslip_iterations = settings.noslip_iterations;
            if (settings.adjacent_collision) {
                options.disableflags |= mjDSBL_FILTERPARENT;
            } else {
                options.disableflags &= ~mjDSBL_FILTERPARENT;
            }
        }

        class MuJoCoWorld final : public WorldBackend {
        public:
            bool configure(std::span<const BackendOption> options) override;
            BodyId add_body(const SpatialInertia3&, BodyState, Vec3, std::string_view name) override;
            bool add_revolute_joint(const RevoluteJoint&, std::string_view name) override;
            ArticulationId add_articulation(robotics::Articulation3D& kinematics,
                                           std::span<const ActuatorModel> actuators, Vec3 gravity,
                                           std::string_view name) override;
            bool finalize(const WorldModel* description, std::string_view diagnostic) override;

            BodyState body_state(BodyId) const noexcept override { return {}; }
            bool set_body_velocity(BodyId, Screw3) noexcept override { return error("no independent rigid bodies"); }
            bool set_base_velocity(ArticulationId, Screw3 velocity) noexcept override;
            void set_body_wrench(BodyId, Screw3) noexcept override { error("no independent rigid bodies"); }
            double body_energy(BodyId) const noexcept override { return 0.0; }
            double articulation_energy(ArticulationId) const noexcept override {
                return kinematics_->total_energy(gravity_);
            }
            Vec3 articulation_gravity(ArticulationId) const noexcept override { return gravity_; }
            ActuatorState actuator_state(ArticulationId, std::size_t channel) const noexcept override;
            bool set_actuator_command(ArticulationId, std::size_t channel, double effort,
                                      std::optional<double> limit) noexcept override;

            bool uses_scene_contacts() const noexcept override { return false; }
            bool set_contacts(std::span<const Contact>, std::vector<std::uint64_t>) override {
                return error("MuJoCo computes its own contacts");
            }
            ContactSummary contact_summary() const noexcept override { return contacts_; }
            bool step(double dt) override;

        private:
            void set_contact_settings();
            bool sync_kinematics();
            bool check_warnings() const;
            void read_contacts(double dt);

            robotics::Articulation3D* kinematics_ = nullptr;
            Vec3 gravity_ = Vec3::zero();
            ContactSettings settings_;
            ContactSummary contacts_;
            std::vector<Motor> motors_;
            std::vector<JointAddress> joints_;
            JointAddress base_{};
            std::unique_ptr<mjModel, decltype(&mj_deleteModel)> model_{nullptr, mj_deleteModel};
            std::unique_ptr<mjData, decltype(&mj_deleteData)> data_{nullptr, mj_deleteData};
        };

        bool MuJoCoWorld::configure(std::span<const BackendOption> options) {
            ContactSettings settings = settings_;
            for (const auto& option : options) {
                if (const auto* value = std::get_if<double>(&option.value); value && std::isfinite(*value)) {
                    if (option.name == "contact_friction_coefficient" && *value >= 0.0) {
                        settings.friction = *value;
                        continue;
                    }
                    if (option.name == "contact_time_constant" && *value > 0.0) {
                        settings.time_constant = *value;
                        continue;
                    }
                    if (option.name == "contact_damping_ratio" && *value > 0.0) {
                        settings.damping_ratio = *value;
                        continue;
                    }
                }
                if (const auto* value = std::get_if<int>(&option.value);
                    option.name == "noslip_iterations" && value && *value >= 0) {
                    settings.noslip_iterations = *value;
                    continue;
                }
                if (const auto* value = std::get_if<bool>(&option.value);
                    option.name == "adjacent_unit_collision_enabled" && value) {
                    settings.adjacent_collision = *value;
                    continue;
                }
                tc::Log::error("[MuJoCoWorld] invalid or unknown option '%.*s'",
                               static_cast<int>(option.name.size()), option.name.data());
                return false;
            }
            if (settings != settings_) {
                settings_ = settings;
                if (model_) {
                    set_contact_settings();
                }
            }
            return true;
        }

        BodyId MuJoCoWorld::add_body(const SpatialInertia3&, BodyState, Vec3, std::string_view name) {
            tc::Log::error("[MuJoCoWorld] independent body '%.*s' is unsupported",
                           static_cast<int>(name.size()), name.data());
            return {};
        }

        bool MuJoCoWorld::add_revolute_joint(const RevoluteJoint&, std::string_view name) {
            tc::Log::error("[MuJoCoWorld] standalone joint '%.*s' is unsupported",
                           static_cast<int>(name.size()), name.data());
            return false;
        }

        ArticulationId MuJoCoWorld::add_articulation(robotics::Articulation3D& kinematics,
                                                     std::span<const ActuatorModel> actuators, Vec3 gravity,
                                                     std::string_view name) {
            if (kinematics_ || !kinematics.has_floating_base()) {
                tc::Log::error("[MuJoCoWorld] '%.*s' is outside the supported single floating articulation",
                               static_cast<int>(name.size()), name.data());
                return {};
            }
            for (const auto& actuator : actuators) {
                if (actuator.joint_index >= kinematics.unit_count() ||
                    !std::isfinite(actuator.effort_limit) || actuator.effort_limit < 0.0) {
                    tc::Log::error("[MuJoCoWorld] invalid effort channel '%s'", actuator.diagnostic_name.c_str());
                    return {};
                }
            }
            kinematics_ = &kinematics;
            gravity_ = gravity;
            for (const auto& actuator : actuators) {
                motors_.push_back(Motor{actuator.joint_index, actuator.effort_limit});
            }
            return {0};
        }

        bool MuJoCoWorld::finalize(const WorldModel* description, std::string_view diagnostic) {
            if (!description || !kinematics_) {
                tc::Log::error("[MuJoCoWorld] scene model unavailable: %.*s",
                               static_cast<int>(diagnostic.size()), diagnostic.empty() ? "" : diagnostic.data());
                return false;
            }
            if (description->units.size() != kinematics_->unit_count() ||
                description->initial_state.coordinates.size() != description->units.size() ||
                description->initial_state.velocities.size() != description->units.size()) {
                return error("scene model has inconsistent articulation dimensions");
            }
            settings_.friction = description->contact_friction_coefficient;
            settings_.adjacent_collision = description->adjacent_unit_collision_enabled;

            std::unique_ptr<mjSpec, decltype(&mj_deleteSpec)> spec(mj_makeSpec(), mj_deleteSpec);
            if (!spec) {
                return error("could not create model specification");
            }
            spec->compiler.degree = false;
            spec->compiler.alignfree = false;
            spec->compiler.inertiafromgeom = mjINERTIAFROMGEOM_FALSE;
            spec->option.integrator = mjINT_IMPLICITFAST;
            spec->option.cone = mjCONE_ELLIPTIC;
            store(spec->option.gravity, gravity_);
            set_solver_options(spec->option, settings_);

            mjsBody* world = mjs_findBody(spec.get(), "world");
            mjsBody* base = mjs_addBody(world, nullptr);
            const auto& initial_base = description->floating_base;
            set_inertia(*base, initial_base.inertia);
            store(base->pos, initial_base.pose_world.lin);
            store(base->quat, initial_base.pose_world.ang);
            mjs_setName(mjs_addFreeJoint(base)->element, "floating_base");

            std::vector<mjsBody*> units;
            units.reserve(description->units.size());
            for (const auto& unit : description->units) {
                const auto top_level = unit.parent_unit == robotics::articulation_root_frame;
                if (!top_level && unit.parent_unit >= units.size()) {
                    return error("invalid unit parent in the scene model");
                }
                mjsBody* body = mjs_addBody(top_level ? base : units[unit.parent_unit], nullptr);
                set_inertia(*body, unit.inertia);
                store(body->pos, unit.parent_to_unit_zero.lin);
                store(body->quat, unit.parent_to_unit_zero.ang);
                mjsJoint* joint = mjs_addJoint(body, nullptr);
                mjs_setName(joint->element, joint_name(units.size()).c_str());
                if (!set_joint(*joint, unit)) {
                    return false;
                }
                units.push_back(body);
            }

            for (const auto& collider : description->colliders) {
                mjsBody* owner = world;
                if (collider.frame == ColliderFrame::FloatingBase) {
                    owner = base;
                } else if (collider.frame == ColliderFrame::ArticulationUnit) {
                    if (collider.unit_index >= units.size()) {
                        tc::Log::error("[MuJoCoWorld] invalid unit for collider '%s'", collider.diagnostic_name.c_str());
                        return false;
                    }
                    owner = units[collider.unit_index];
                }
                mjsGeom* geometry = mjs_addGeom(owner, nullptr);
                store(geometry->pos, collider.pose_in_frame.lin);
                store(geometry->quat, collider.pose_in_frame.ang);
                if (const auto* sphere = std::get_if<Sphere>(&collider.shape)) {
                    geometry->type = mjGEOM_SPHERE;
                    geometry->size[0] = sphere->radius;
                } else {
                    geometry->type = mjGEOM_BOX;
                    store(geometry->size, std::get<Box>(collider.shape).half_size);
                }
            }

            model_.reset(mj_compile(spec.get(), nullptr));
            if (!model_) {
                tc::Log::error("[MuJoCoWorld] model compilation failed: %s", mjs_getError(spec.get()));
                return false;
            }
            data_.reset(mj_makeData(model_.get()));
            if (!data_) {
                return error("could not allocate model state");
            }
            const auto address = [this](const std::string& name) -> std::optional<JointAddress> {
                const int id = mj_name2id(model_.get(), mjOBJ_JOINT, name.c_str());
                if (id < 0) {
                    tc::Log::error("[MuJoCoWorld] compiled model is missing joint '%s'", name.c_str());
                    return std::nullopt;
                }
                return JointAddress{model_->jnt_qposadr[id], model_->jnt_dofadr[id]};
            };
            const auto base_joint = address("floating_base");
            if (!base_joint) {
                return false;
            }
            base_ = *base_joint;
            joints_.reserve(units.size());
            for (std::size_t index = 0; index < units.size(); ++index) {
                const auto joint = address(joint_name(index));
                if (!joint) {
                    return false;
                }
                joints_.push_back(*joint);
                data_->qpos[joint->position] = description->initial_state.coordinates[index];
                data_->qvel[joint->velocity] = description->initial_state.velocities[index];
            }
            // qpos stores the world pose, and the free joint velocity uses a
            // world translation followed by a body-local angular velocity.
            store(data_->qpos + base_.position, initial_base.pose_world.lin);
            store(data_->qpos + base_.position + 3, initial_base.pose_world.ang);
            store(data_->qvel + base_.velocity, initial_base.pose_world.ang.rotate(initial_base.velocity_local.lin));
            store(data_->qvel + base_.velocity + 3, initial_base.velocity_local.ang);
            set_contact_settings();
            mj_forward(model_.get(), data_.get());
            return check_warnings();
        }

        void MuJoCoWorld::set_contact_settings() {
            set_solver_options(model_->opt, settings_);
            for (int geom = 0; geom < model_->ngeom; ++geom) {
                model_->geom_condim[geom] = settings_.friction > 0.0 ? 3 : 1;
                model_->geom_friction[3 * geom] = settings_.friction;
                model_->geom_solref[mjNREF * geom] = settings_.time_constant;
                model_->geom_solref[mjNREF * geom + 1] = settings_.damping_ratio;
            }
        }

        bool MuJoCoWorld::set_base_velocity(ArticulationId, Screw3 velocity) noexcept {
            if (!data_ || !velocity.is_finite()) {
                return error("invalid floating-base velocity");
            }
            const Pose3 pose = kinematics_->floating_base()->pose_world;
            if (kinematics_->set_floating_base_state(pose, velocity) != robotics::Articulation3DDiagnostic::None) {
                return error("could not update the floating-base velocity in Termin");
            }
            store(data_->qvel + base_.velocity, pose.ang.rotate(velocity.lin));
            store(data_->qvel + base_.velocity + 3, velocity.ang);
            return true;
        }

        ActuatorState MuJoCoWorld::actuator_state(ArticulationId, std::size_t channel) const noexcept {
            const auto& motor = motors_[channel];
            return {motor.limit, motor.applied, motor.saturated};
        }

        bool MuJoCoWorld::set_actuator_command(ArticulationId, std::size_t channel, double effort,
                                             std::optional<double> limit) noexcept {
            if (channel >= motors_.size() || !std::isfinite(effort) ||
                (limit && (!std::isfinite(*limit) || *limit < 0.0))) {
                return error("invalid motor effort or limit");
            }
            auto& motor = motors_[channel];
            if (limit) {
                motor.limit = *limit;
            }
            motor.command = effort;
            return true;
        }

        bool MuJoCoWorld::check_warnings() const {
            for (int index = 0; index < mjNWARNING; ++index) {
                if (const auto warning = data_->warning[index]; warning.number > 0) {
                    tc::Log::error("[MuJoCoWorld] %s", mju_warningText(index, warning.lastinfo));
                    return false;
                }
            }
            return true;
        }

        bool MuJoCoWorld::sync_kinematics() {
            auto& state = Readback::state(*kinematics_);
            auto& base = *Readback::floating_base(*kinematics_);
            const auto* pose = data_->qpos + base_.position;
            const auto* velocity = data_->qvel + base_.velocity;
            const Quat orientation = load_quat(pose + 3);
            base.pose_world = Pose3{orientation, load_vec(pose)};
            base.velocity_local = Screw3{load_vec(velocity + 3), orientation.inverse_rotate(load_vec(velocity))};
            for (std::size_t index = 0; index < joints_.size(); ++index) {
                const auto& joint = joints_[index];
                state.coordinates[index] = data_->qpos[joint.position];
                state.velocities[index] = data_->qvel[joint.velocity];
            }
            return Readback::update_kinematics(*kinematics_) || error("MuJoCo returned invalid articulation state");
        }

        void MuJoCoWorld::read_contacts(double dt) {
            contacts_ = {};
            contacts_.count = data_->ncon;
            if (data_->ncon > 0) {
                contacts_.minimum_gap = std::numeric_limits<double>::infinity();
            }
            for (int index = 0; index < data_->ncon; ++index) {
                const mjContact& contact = data_->contact[index];
                contacts_.minimum_gap = std::min<double>(contacts_.minimum_gap, contact.dist);
                if (contact.efc_address < 0) {
                    continue;
                }
                mjtNum force[6];
                mj_contactForce(model_.get(), data_.get(), index, force);
                const double normal = std::max<double>(force[0], 0.0);
                contacts_.active_count += normal > 0.0;
                contacts_.normal_reaction_sum += normal;
                contacts_.normal_reaction_linf = std::max(contacts_.normal_reaction_linf, normal);
                contacts_.normal_impulse_sum += normal * dt;
                if (contact.dim >= 3) {
                    // With the elliptic cone these rows are the two
                    // tangential relative velocity components.
                    const auto* velocity = data_->efc_vel + contact.efc_address;
                    const double speed = std::hypot(velocity[1], velocity[2]);
                    contacts_.tangent_speed_linf = std::max(contacts_.tangent_speed_linf, speed);
                    contacts_.sliding_count += normal > 0.0 && speed > 1.0e-4;
                    contacts_.tangent_impulse_sum += std::hypot(force[1], force[2]) * dt;
                    contacts_.friction_capacity_sum += contact.friction[0] * normal * dt;
                    contacts_.friction_work += (force[1] * velocity[1] + force[2] * velocity[2]) * dt;
                }
            }
        }

        bool MuJoCoWorld::step(double dt) {
            if (!data_ || !std::isfinite(dt) || dt <= 0.0) {
                return error("invalid world step");
            }
            model_->opt.timestep = dt;
            std::fill_n(data_->qfrc_applied, model_->nv, 0.0);
            for (auto& motor : motors_) {
                motor.applied = std::clamp(motor.command, -motor.limit, motor.limit);
                motor.saturated = motor.applied != motor.command;
                data_->qfrc_applied[joints_[motor.unit].velocity] += motor.applied;
            }
            mj_step(model_.get(), data_.get());
            if (!check_warnings() || !sync_kinematics()) {
                return false;
            }
            read_contacts(dt);
            return true;
        }

        WorldBackendRegistration registration;

        int32_t init(const termin_native_module_host_v1*, termin_native_module_error* error) {
            if (mj_version() != mjVERSION_HEADER) {
                termin_native_module_set_error(error, "MuJoCo library version differs from the module headers");
                return 1;
            }
            if (!registration.register_factory("mujoco", []() -> std::unique_ptr<WorldBackend> {
                    return std::make_unique<MuJoCoWorld>();
                })) {
                termin_native_module_set_error(error, "physics world backend 'mujoco' is already registered");
                return 1;
            }
            return 0;
        }

        int32_t shutdown(const termin_native_module_host_v1*, termin_native_module_error* error) {
            if (!registration.try_unregister()) {
                termin_native_module_set_error(error, "physics world backend 'mujoco' still has active worlds");
                return 1;
            }
            return 0;
        }
    }

    TERMIN_NATIVE_MODULE_DESCRIPTOR_V1(
        "physics_world_mujoco", "1.0.0", "mujoco-" TERMIN_MODULE_STRINGIFY(mjVERSION_HEADER),
        TERMIN_NATIVE_MODULE_CAP_PHYSICS_WORLD_BACKENDS, init, shutdown);
} // namespace termin::physics_world_mujoco

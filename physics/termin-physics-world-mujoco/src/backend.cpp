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

        struct RigidBody {
            SpatialInertia3 inertia;
            BodyState initial;
            Vec3 gravity;
            JointAddress joint{};
            Screw3 wrench_world = Screw3::zero();
        };

        struct Motor {
            std::size_t unit;
            double limit;
            double command = 0.0;
            double applied = 0.0;
            bool saturated = false;
        };

        struct Robot {
            robotics::Articulation3D* kinematics;
            std::vector<Motor> motors;
            std::vector<JointAddress> joints;
            JointAddress base{};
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

        mjsBody* add_free_body(mjsBody* world, const SpatialInertia3& inertia, const Pose3& pose, const char* joint_name) {
            mjsBody* body = mjs_addBody(world, nullptr);
            set_inertia(*body, inertia);
            store(body->pos, pose.lin);
            store(body->quat, pose.ang);
            mjs_setName(mjs_addFreeJoint(body)->element, joint_name);
            return body;
        }

        // A free joint stores world position and orientation, with linear
        // velocity in world axes and angular velocity in body axes.
        BodyState free_body_state(const mjData& data, JointAddress joint) {
            const auto* pose = data.qpos + joint.position;
            const auto* velocity = data.qvel + joint.velocity;
            const Quat orientation = load_quat(pose + 3);
            return {
                {orientation, load_vec(pose)},
                {load_vec(velocity + 3), orientation.inverse_rotate(load_vec(velocity))},
            };
        }

        void store_free_velocity(mjData& data, JointAddress joint, Quat orientation, Screw3 velocity) {
            store(data.qvel + joint.velocity, orientation.rotate(velocity.lin));
            store(data.qvel + joint.velocity + 3, velocity.ang);
        }

        void store_free_state(mjData& data, JointAddress joint, const BodyState& state) {
            store(data.qpos + joint.position, state.pose.lin);
            store(data.qpos + joint.position + 3, state.pose.ang);
            store_free_velocity(data, joint, state.pose.ang, state.velocity_local);
        }

        std::string body_joint_name(std::size_t body) {
            return "free_body_" + std::to_string(body);
        }

        std::string joint_name(std::size_t robot, std::size_t unit) {
            return "joint_" + std::to_string(robot) + "_" + std::to_string(unit);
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

            BodyState body_state(BodyId body) const noexcept override;
            bool set_body_velocity(BodyId body, Screw3 velocity) noexcept override;
            bool set_base_velocity(ArticulationId, Screw3 velocity) noexcept override;
            void set_body_wrench(BodyId body, Screw3 wrench) noexcept override;
            double body_energy(BodyId body) const noexcept override;
            double articulation_energy(ArticulationId id) const noexcept override {
                if (id.value >= robots_.size()) {
                    error("invalid articulation for energy");
                    return std::numeric_limits<double>::quiet_NaN();
                }
                return robots_[id.value].kinematics->total_energy(gravity_);
            }
            Vec3 articulation_gravity(ArticulationId) const noexcept override { return gravity_; }
            ActuatorState actuator_state(ArticulationId, std::size_t channel) const noexcept override;
            bool set_actuator_command(ArticulationId, std::size_t channel, double effort,
                                      std::optional<double> limit) noexcept override;

            bool uses_scene_contacts() const noexcept override { return false; }
            bool set_contacts(std::span<const Contact>, const ContactGroupFilter&) override {
                return error("MuJoCo computes its own contacts");
            }
            ContactSummary contact_summary() const noexcept override { return contacts_; }
            bool step(double dt) override;

        private:
            void set_contact_settings();
            bool sync_kinematics(Robot& robot);
            bool check_warnings() const;
            void read_contacts(double dt);

            std::vector<Robot> robots_;
            Vec3 gravity_ = Vec3::zero();
            ContactSettings settings_;
            ContactSummary contacts_;
            std::vector<RigidBody> bodies_;
            std::vector<RevoluteJoint> hinges_;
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

        BodyId MuJoCoWorld::add_body(const SpatialInertia3& inertia, BodyState initial, Vec3 gravity,
                                    std::string_view name) {
            if (model_ || !inertia.is_valid() || !initial.pose.is_finite() ||
                initial.pose.ang.norm() <= 1.0e-10 || !initial.velocity_local.is_finite() || !gravity.is_finite()) {
                tc::Log::error("[MuJoCoWorld] could not register independent body '%.*s'",
                               static_cast<int>(name.size()), name.data());
                return {};
            }
            const BodyId id{bodies_.size()};
            initial.pose = initial.pose.normalized();
            bodies_.push_back({inertia, initial, gravity});
            return id;
        }

        bool MuJoCoWorld::add_revolute_joint(const RevoluteJoint& joint, std::string_view name) {
            if (model_ || joint.body_a.value >= bodies_.size() ||
                (joint.body_b && joint.body_b.value >= bodies_.size()) || joint.body_a == joint.body_b ||
                !joint.anchor_a.is_finite() || !joint.anchor_b.is_finite() ||
                !joint.axis_a.is_finite() || !joint.axis_b.is_finite() ||
                joint.axis_a.norm() < 1.e-10 || joint.axis_b.norm() < 1.e-10) {
                tc::Log::error("[MuJoCoWorld] invalid revolute joint '%.*s'", static_cast<int>(name.size()), name.data());
                return false;
            }
            hinges_.push_back(joint);
            return true;
        }

        // Two coincident point pairs constrain translation and tilt while leaving rotation
        // about their common line free. This works for closed chains and world anchors
        // without changing the address or coordinate convention of a free body.
        void add_hinge_sites(mjSpec& spec, mjsBody& body_a, mjsBody& body_b,
                             const RevoluteJoint& joint, std::size_t index) {
            for (int end = 0; end < 2; ++end) {
                const double offset = end == 0 ? -0.5 : 0.5;
                const std::string prefix = "hinge_" + std::to_string(index) + "_" + std::to_string(end);
                const std::string a = prefix + "_a";
                const std::string b = prefix + "_b";
                mjsSite* sa = mjs_addSite(&body_a, nullptr);
                mjsSite* sb = mjs_addSite(&body_b, nullptr);
                mjs_setName(sa->element, a.c_str());
                mjs_setName(sb->element, b.c_str());
                store(sa->pos, joint.anchor_a + joint.axis_a.normalized() * offset);
                store(sb->pos, joint.anchor_b + joint.axis_b.normalized() * offset);
                mjsEquality* pin = mjs_addEquality(&spec, nullptr);
                pin->type = mjEQ_CONNECT;
                pin->objtype = mjOBJ_SITE;
                // Before MuJoCo 3.7, connect omits Jdot*v. Correct the resulting
                // drift on fast swings with a critically damped 10 ms response.
                pin->solref[0] = 0.01;
                pin->solref[1] = 1.0;
                mjs_setString(pin->name1, a.c_str());
                mjs_setString(pin->name2, b.c_str());
            }
        }

        ArticulationId MuJoCoWorld::add_articulation(robotics::Articulation3D& kinematics,
                                                     std::span<const ActuatorModel> actuators, Vec3 gravity,
                                                     std::string_view name) {
            if (model_ || !kinematics.has_floating_base() || (!robots_.empty() && (gravity - gravity_).norm() > 0.)) {
                tc::Log::error("[MuJoCoWorld] '%.*s' requires a floating base and common world gravity before compilation",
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
            Robot robot{&kinematics};
            gravity_ = gravity;
            for (const auto& actuator : actuators) {
                robot.motors.push_back(Motor{actuator.joint_index, actuator.effort_limit});
            }
            robots_.push_back(std::move(robot));
            return {robots_.size() - 1};
        }

        bool MuJoCoWorld::finalize(const WorldModel* description, std::string_view diagnostic) {
            if (!description || description->articulations.size() != robots_.size()) {
                tc::Log::error("[MuJoCoWorld] scene model unavailable: %.*s",
                               static_cast<int>(diagnostic.size()), diagnostic.empty() ? "" : diagnostic.data());
                return false;
            }
            gravity_ = description->gravity;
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
            std::vector<mjsBody*> bases;
            std::vector<std::vector<mjsBody*>> unit_bodies(robots_.size());
            for (std::size_t i = 0; i < robots_.size(); ++i) {
                const auto& snapshot = description->articulations[i];
                if (snapshot.units.size() != robots_[i].kinematics->unit_count() ||
                    snapshot.initial_state.coordinates.size() != snapshot.units.size() ||
                    snapshot.initial_state.velocities.size() != snapshot.units.size()) {
                    return error("scene model has inconsistent articulation dimensions");
                }
                const auto& initial_base = snapshot.floating_base;
                mjsBody* base = add_free_body(world, initial_base.inertia, initial_base.pose_world, ("base_" + std::to_string(i)).c_str());

                bases.push_back(base);
                auto& units = unit_bodies[i];
                units.reserve(snapshot.units.size());
                for (const auto& unit : snapshot.units) {
                    const auto top_level = unit.parent_unit == robotics::articulation_root_frame;
                    if (!top_level && unit.parent_unit >= units.size()) {
                        return error("invalid unit parent in the scene model");
                    }
                    mjsBody* body = mjs_addBody(top_level ? base : units[unit.parent_unit], nullptr);
                    set_inertia(*body, unit.inertia);
                    store(body->pos, unit.parent_to_unit_zero.lin);
                    store(body->quat, unit.parent_to_unit_zero.ang);
                    mjsJoint* joint = mjs_addJoint(body, nullptr);
                    mjs_setName(joint->element, joint_name(i, units.size()).c_str());
                    if (!set_joint(*joint, unit)) {
                        return false;
                    }
                    units.push_back(body);
                }
            }

            std::vector<mjsBody*> independent_bodies;
            independent_bodies.reserve(bodies_.size());
            for (std::size_t index = 0; index < bodies_.size(); ++index) {
                const auto& body = bodies_[index];
                if ((body.gravity - gravity_).norm() > 0.0) {
                    return error("independent body gravity differs from the world gravity");
                }
                independent_bodies.push_back(add_free_body(world, body.inertia, body.initial.pose,
                                                           body_joint_name(index).c_str()));
            }

            for (std::size_t i = 0; i < hinges_.size(); ++i) {
                const auto& joint = hinges_[i];
                auto* second = joint.body_b ? independent_bodies[joint.body_b.value] : world;
                add_hinge_sites(*spec, *independent_bodies[joint.body_a.value], *second, joint, i);
            }

            for (const auto& collider : description->colliders) {
                mjsBody* owner = nullptr;
                switch (collider.frame) {
                case ColliderFrame::World:
                    owner = world;
                    break;
                case ColliderFrame::FloatingBase:
                    if (collider.articulation_index < bases.size()) {
                        owner = bases[collider.articulation_index];
                    }
                    break;
                case ColliderFrame::ArticulationUnit:
                    if (collider.articulation_index < unit_bodies.size() &&
                        collider.frame_index < unit_bodies[collider.articulation_index].size()) {
                        owner = unit_bodies[collider.articulation_index][collider.frame_index];
                    }
                    break;
                case ColliderFrame::IndependentBody:
                    if (collider.frame_index < independent_bodies.size()) {
                        owner = independent_bodies[collider.frame_index];
                    }
                    break;
                }
                if (!owner) {
                    tc::Log::error("[MuJoCoWorld] invalid frame for collider '%s'", collider.diagnostic_name.c_str());
                    return false;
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
            for (std::size_t i = 0; i < robots_.size(); ++i) {
                auto& robot = robots_[i];
                const auto& snapshot = description->articulations[i];
                const auto& initial_base = snapshot.floating_base;
                const auto base_joint = address("base_" + std::to_string(i));
                if (!base_joint) {
                    return false;
                }
                robot.base = *base_joint;
                robot.joints.reserve(snapshot.units.size());
                for (std::size_t index = 0; index < snapshot.units.size(); ++index) {
                    const auto joint = address(joint_name(i, index));
                    if (!joint) {
                        return false;
                    }
                    robot.joints.push_back(*joint);
                    data_->qpos[joint->position] = snapshot.initial_state.coordinates[index];
                    data_->qvel[joint->velocity] = snapshot.initial_state.velocities[index];
                }
                store_free_state(*data_, robot.base, {initial_base.pose_world, initial_base.velocity_local});
            }
            for (std::size_t index = 0; index < bodies_.size(); ++index) {
                const auto joint = address(body_joint_name(index));
                if (!joint) {
                    return false;
                }
                auto& body = bodies_[index];
                body.joint = *joint;
                store_free_state(*data_, body.joint, body.initial);
            }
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

        BodyState MuJoCoWorld::body_state(BodyId id) const noexcept {
            if (id.value >= bodies_.size()) {
                error("invalid independent body");
                return {};
            }
            const auto& body = bodies_[id.value];
            return data_ ? free_body_state(*data_, body.joint) : body.initial;
        }

        bool MuJoCoWorld::set_body_velocity(BodyId id, Screw3 velocity) noexcept {
            if (!data_ || id.value >= bodies_.size() || !velocity.is_finite()) {
                return error("invalid independent body or velocity");
            }
            const auto joint = bodies_[id.value].joint;
            store_free_velocity(*data_, joint, load_quat(data_->qpos + joint.position + 3), velocity);
            return true;
        }

        void MuJoCoWorld::set_body_wrench(BodyId id, Screw3 wrench) noexcept {
            if (id.value >= bodies_.size()) {
                error("invalid independent body for wrench");
                return;
            }
            bodies_[id.value].wrench_world = wrench;
        }

        double MuJoCoWorld::body_energy(BodyId id) const noexcept {
            if (id.value >= bodies_.size()) {
                error("invalid independent body for energy");
                return std::numeric_limits<double>::quiet_NaN();
            }
            const auto& body = bodies_[id.value];
            const auto state = body_state(id);
            const Vec3 center_world = state.pose.transform_point(body.inertia.inertia_frame.lin);
            return body.inertia.kinetic_energy(state.velocity_local) -
                   body.inertia.mass * body.gravity.dot(center_world);
        }

        bool MuJoCoWorld::set_base_velocity(ArticulationId id, Screw3 velocity) noexcept {
            if (!data_ || id.value >= robots_.size() || !velocity.is_finite()) {
                return error("invalid floating-base velocity");
            }
            auto& robot = robots_[id.value];
            const Pose3 pose = robot.kinematics->floating_base()->pose_world;
            if (robot.kinematics->set_floating_base_state(pose, velocity) != robotics::Articulation3DDiagnostic::None) {
                return error("could not update the floating-base velocity in Termin");
            }
            store_free_velocity(*data_, robot.base, pose.ang, velocity);
            return true;
        }

        ActuatorState MuJoCoWorld::actuator_state(ArticulationId id, std::size_t channel) const noexcept {
            if (id.value >= robots_.size() || channel >= robots_[id.value].motors.size()) {
                error("invalid actuator");
                return {};
            }
            const auto& motor = robots_[id.value].motors[channel];
            return {motor.limit, motor.applied, motor.saturated};
        }

        bool MuJoCoWorld::set_actuator_command(ArticulationId id, std::size_t channel, double effort,
                                             std::optional<double> limit) noexcept {
            if (id.value >= robots_.size() || channel >= robots_[id.value].motors.size() || !std::isfinite(effort) ||
                (limit && (!std::isfinite(*limit) || *limit < 0.0))) {
                return error("invalid motor effort or limit");
            }
            auto& motor = robots_[id.value].motors[channel];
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

        bool MuJoCoWorld::sync_kinematics(Robot& robot) {
            auto& state = Readback::state(*robot.kinematics);
            auto& base = *Readback::floating_base(*robot.kinematics);
            const auto base_state = free_body_state(*data_, robot.base);
            base.pose_world = base_state.pose;
            base.velocity_local = base_state.velocity_local;
            for (std::size_t index = 0; index < robot.joints.size(); ++index) {
                const auto& joint = robot.joints[index];
                state.coordinates[index] = data_->qpos[joint.position];
                state.velocities[index] = data_->qvel[joint.velocity];
            }
            return Readback::update_kinematics(*robot.kinematics) || error("MuJoCo returned invalid articulation state");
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
            for (const auto& body : bodies_) {
                if (!body.wrench_world.is_finite()) {
                    return error("invalid independent body wrench");
                }
                const Quat orientation = load_quat(data_->qpos + body.joint.position + 3);
                auto* force = data_->qfrc_applied + body.joint.velocity;
                store(force, body.wrench_world.lin);
                store(force + 3, orientation.inverse_rotate(body.wrench_world.ang));
            }
            for (auto& robot : robots_) {
                for (auto& motor : robot.motors) {
                    motor.applied = std::clamp(motor.command, -motor.limit, motor.limit);
                    motor.saturated = motor.applied != motor.command;
                    data_->qfrc_applied[robot.joints[motor.unit].velocity] += motor.applied;
                }
            }
            mj_step(model_.get(), data_.get());
            if (!check_warnings()) {
                return false;
            }
            for (auto& robot : robots_) {
                if (!sync_kinematics(robot)) {
                    return false;
                }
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

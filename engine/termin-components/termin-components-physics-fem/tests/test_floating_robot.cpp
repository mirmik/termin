#include "guard_main.h"

#include "fem_test_support.hpp"
#ifdef TERMIN_TEST_MUJOCO_PACKAGE
#include "mujoco_test_module.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

#include <components/collider_component.hpp>
#include <components/rotator_component.hpp>
#include <termin/physics_fem/components.hpp>
#include <termin/robotics/articulation3d.hpp>
#include <termin/tc_scene.hpp>

using termin::physics_fem::test::add_sphere_collider;
using termin::physics_fem::test::register_test_component_types;

namespace {

    struct StandingRobotScene {
        termin::TcSceneRef scene;
        termin::Entity root;
        termin::FEMPhysicsWorldComponent* world = nullptr;
        termin::FEMArticulationComponent* articulation = nullptr;
        termin::FEMRigidBodyComponent* base = nullptr;
        std::array<termin::RotatorComponent*, 8> joints{};
        std::array<termin::FEMRigidBodyComponent*, 8> legs{};
        std::array<termin::FEMArticulationMotorComponent*, 8> motors{};
        std::array<termin::FEMJointServoComponent*, 8> servos{};
    };

    StandingRobotScene make_standing_robot_scene(termin::Vec3 root_position = {0.0, 0.0, 1.67},
                                                 termin::Quat root_rotation = termin::Quat::identity()) {
        using namespace termin;

        StandingRobotScene result;
        result.scene = TcSceneRef::create("standing articulated robot");

        Entity terrain = result.scene.create_entity("Terrain");
        terrain.transform().set_local_position({0.0, 0.0, -0.25});
        auto* terrain_collider = new ColliderComponent();
        terrain_collider->box_size = {8.0, 8.0, 0.5};
        terrain.add_component(terrain_collider);

        result.root = result.scene.create_entity("Robot Base");
        result.root.transform().set_local_position(root_position);
        result.root.transform().set_local_rotation(root_rotation);
        result.articulation = new FEMArticulationComponent();
        result.articulation->base_mode = static_cast<int>(FEMArticulationBaseMode::Floating);
        result.root.add_component(result.articulation);
        result.base = new FEMRigidBodyComponent();
        result.base->mass = 8.0;
        result.base->inertia_diagonal = {1.1, 1.6, 1.9};
        result.root.add_component(result.base);
        auto* base_collider = new ColliderComponent();
        base_collider->box_size = {1.4, 1.0, 0.4};
        result.root.add_component(base_collider);

        constexpr std::array<double, 4> hip_x{-0.58, 0.58, -0.58, 0.58};
        constexpr std::array<double, 4> hip_y{-0.4, -0.4, 0.4, 0.4};
        constexpr std::array<double, 4> side_sign{1.0, -1.0, 1.0, -1.0};
        constexpr std::array<const char*, 4> hip_names{
            "Front Left Hip",
            "Front Right Hip",
            "Rear Left Hip",
            "Rear Right Hip",
        };
        constexpr std::array<const char*, 4> upper_leg_names{
            "Front Left Upper Leg",
            "Front Right Upper Leg",
            "Rear Left Upper Leg",
            "Rear Right Upper Leg",
        };
        constexpr std::array<const char*, 4> knee_names{
            "Front Left Knee",
            "Front Right Knee",
            "Rear Left Knee",
            "Rear Right Knee",
        };
        constexpr std::array<const char*, 4> lower_leg_names{
            "Front Left Lower Leg",
            "Front Right Lower Leg",
            "Rear Left Lower Leg",
            "Rear Right Lower Leg",
        };
        constexpr std::array<const char*, 4> foot_names{
            "Front Left Foot Effector",
            "Front Right Foot Effector",
            "Rear Left Foot Effector",
            "Rear Right Foot Effector",
        };
        const auto add_servo = [&result](Entity joint_entity, std::size_t index, double target) {
            result.joints[index] = new RotatorComponent();
            joint_entity.add_component(result.joints[index]);
            result.joints[index]->set_axis({0.0, 1.0, 0.0});
            result.joints[index]->set_coordinate_scale(std::numbers::pi_v<double> / 180.0);
            result.joints[index]->coordinate = target;

            result.motors[index] = new FEMArticulationMotorComponent();
            result.motors[index]->maximum_effort = 40.0;
            joint_entity.add_component(result.motors[index]);

            result.servos[index] = new FEMJointServoComponent();
            result.servos[index]->target_coordinate = target;
            result.servos[index]->position_gain = 100.0;
            result.servos[index]->velocity_gain = 15.0;
            result.servos[index]->feed_forward_effort = 0.0;
            joint_entity.add_component(result.servos[index]);
        };

        for (std::size_t branch = 0; branch < hip_x.size(); ++branch) {
            const std::size_t hip_index = branch * 2U;
            const std::size_t knee_index = hip_index + 1U;
            const double hip_target = -15.0 * side_sign[branch];
            const double knee_target = 30.0 * side_sign[branch];

            Entity hip_entity = result.root.create_child(hip_names[branch]);
            add_servo(hip_entity, hip_index, hip_target);
            result.joints[hip_index]->origin_position = {hip_x[branch], hip_y[branch], -0.1};
            result.joints[hip_index]->apply();

            Entity upper_leg = hip_entity.create_child(upper_leg_names[branch]);
            upper_leg.transform().set_local_position({0.0, 0.0, -0.35});
            result.legs[hip_index] = new FEMRigidBodyComponent();
            result.legs[hip_index]->mass = 0.4;
            result.legs[hip_index]->inertia_diagonal = {0.018, 0.018, 0.003};
            upper_leg.add_component(result.legs[hip_index]);

            Entity knee_entity = upper_leg.create_child(knee_names[branch]);
            add_servo(knee_entity, knee_index, knee_target);
            result.joints[knee_index]->origin_position = {0.0, 0.0, -0.35};
            result.joints[knee_index]->apply();

            Entity lower_leg = knee_entity.create_child(lower_leg_names[branch]);
            lower_leg.transform().set_local_position({0.0, 0.0, -0.35});
            result.legs[knee_index] = new FEMRigidBodyComponent();
            result.legs[knee_index]->mass = 0.4;
            result.legs[knee_index]->inertia_diagonal = {0.018, 0.018, 0.003};
            lower_leg.add_component(result.legs[knee_index]);

            Entity foot_effector = lower_leg.create_child(foot_names[branch]);
            foot_effector.transform().set_local_position({0.0, 0.0, -0.35});
            auto* foot_collider = new ColliderComponent();
            foot_collider->collider_type = "Sphere";
            foot_collider->box_size = {0.24, 0.24, 0.24};
            foot_effector.add_component(foot_collider);
        }

        Entity world_entity = result.scene.create_entity("Physics World");
        result.world = new FEMPhysicsWorldComponent();
        result.world->gravity = {0.0, 0.0, -9.81};
        result.scene.set_fixed_timestep(0.002);
        result.world->contact_friction_coefficient = 0.8;
        world_entity.add_component(result.world);
        return result;
    }

    StandingRobotScene make_tilted_standing_robot_scene() {
        // Match Robot Base in fem-standing-robot/Scenes/Main.scene.
        return make_standing_robot_scene({0.0, 0.0, 3.3596982955932617},
                                         termin::Quat{
                                             -0.03302609427971528,
                                             -0.0715192083359704,
                                             -0.002369370458237609,
                                             0.9968894953901635,
                                         });
    }

} // namespace

TEST_CASE("FEM publishes a floating robot model with frame-local collision geometry") {
    using namespace termin;

    register_test_component_types();
    StandingRobotScene fixture = make_standing_robot_scene();
    Entity scaled_foot = fixture.legs[1]->entity().create_child("Scaled Foot");
    scaled_foot.transform().set_local_position({0.1, 0.0, -0.3});
    scaled_foot.transform().set_local_scale({2.0, 3.0, 4.0});
    auto* foot_collider = new ColliderComponent();
    foot_collider->collider_type = "Sphere";
    foot_collider->box_size = {0.24, 0.24, 0.24};
    scaled_foot.add_component(foot_collider);

    Entity ignored = fixture.scene.create_entity("Ignored Capsule");
    ignored.set_layer(7);
    auto* ignored_collider = new ColliderComponent();
    ignored_collider->collider_type = "Capsule";
    ignored.add_component(ignored_collider);
    fixture.world->collision_layer_mask = 1U;

    fixture.world->start();
    REQUIRE(fixture.world->telemetry().initialized);
    const FEMWorldModel* model = fixture.world->initial_model();
    REQUIRE(model != nullptr);
    CHECK(fixture.world->initial_model_diagnostic().empty());
    REQUIRE(model->articulations.size() == 1U);
    const auto& robot = model->articulations.front();
    CHECK(robot.base_entity_id == fixture.root.runtime_id());
    CHECK(robot.floating_base.inertia.mass == 8.0);
    CHECK(robot.floating_base.pose_world.lin.z == 1.67);
    CHECK(model->gravity.z == -9.81);
    CHECK(model->contact_friction_coefficient == 0.8);
    REQUIRE(robot.units.size() == 8U);
    REQUIRE(robot.joints.size() == 8U);
    REQUIRE(robot.actuators.size() == 8U);
    REQUIRE(robot.initial_state.coordinates.size() == 8U);
    REQUIRE(robot.initial_state.velocities.size() == 8U);
    CHECK(robot.units[0].parent_unit == robotics::articulation_root_frame);
    CHECK(robot.units[1].parent_unit == 0U);
    CHECK(robot.joints[1].joint_entity_id == fixture.joints[1]->entity().runtime_id());
    CHECK(robot.joints[1].body_entity_id == fixture.legs[1]->entity().runtime_id());
    CHECK(robot.joints[1].coordinate_scale == std::numbers::pi_v<double> / 180.0);
    CHECK_LT(std::abs(robot.initial_state.coordinates[1] - std::numbers::pi_v<double> / 6.0), 1.0e-12);
    CHECK(robot.actuators[1].joint_index == 1U);
    CHECK(robot.actuators[1].effort_limit == 40.0);

    REQUIRE(model->colliders.size() == 7U);
    const auto find_collider = [model](std::string_view name) {
        return std::find_if(model->colliders.begin(), model->colliders.end(), [name](const auto& value) {
            return value.diagnostic_name == name;
        });
    };
    const auto terrain = find_collider("Terrain");
    REQUIRE(terrain != model->colliders.end());
    CHECK(terrain->frame == FEMWorldColliderFrame::World);
    const auto* box = std::get_if<FEMWorldBox>(&terrain->shape);
    REQUIRE(box != nullptr);
    CHECK(box->half_size.x == 4.0);
    CHECK(box->half_size.z == 0.25);
    CHECK(terrain->pose_in_frame.lin.z == -0.25);

    const auto base = find_collider("Robot Base");
    REQUIRE(base != model->colliders.end());
    CHECK(base->frame == FEMWorldColliderFrame::FloatingBase);
    CHECK_LT(base->pose_in_frame.lin.norm(), 1.0e-12);

    const auto foot = find_collider("Scaled Foot");
    REQUIRE(foot != model->colliders.end());
    CHECK(foot->frame == FEMWorldColliderFrame::ArticulationUnit);
    REQUIRE(foot->frame_index == 1U);
    const auto* sphere = std::get_if<FEMWorldSphere>(&foot->shape);
    REQUIRE(sphere != nullptr);
    CHECK_LT(std::abs(sphere->radius - 0.24), 1.0e-12);
    const robotics::Articulation3D reconstructed(robot.floating_base, robot.units, robot.initial_state);
    REQUIRE(reconstructed.diagnostic() == robotics::Articulation3DDiagnostic::None);
    const Pose3 foot_world = reconstructed.unit_poses_world()[foot->frame_index] * foot->pose_in_frame;
    CHECK_LT((foot_world.lin - scaled_foot.transform().global_position()).norm(), 1.0e-12);

    for (int step = 0; step < 20; ++step) {
        fixture.world->fixed_update(0.002F);
    }
    CHECK(fixture.world->telemetry().successful_steps == 20U);
    CHECK(fixture.root.transform().global_position().z < 1.67);
    REQUIRE(fixture.world->initial_model() == model);
    CHECK(robot.floating_base.pose_world.lin.z == 1.67);
    fixture.scene.destroy();
}

#ifdef TERMIN_TEST_MUJOCO_PACKAGE
TEST_CASE("FEM MuJoCo runs a floating robot with contacts and scene effort limits") {
    using namespace termin;

    physics_fem::test::MujocoTestModule module;
    register_test_component_types();
    StandingRobotScene fixture = make_standing_robot_scene();
    fixture.world->backend_id = "mujoco";
    Entity qopt_root = fixture.scene.create_entity("QOpt World");
    auto* qopt = new FEMPhysicsWorldComponent();
    qopt->scope = static_cast<int>(FEMPhysicsWorldScope::Subtree);
    qopt->gravity = Vec3::zero();
    qopt_root.add_component(qopt);
    Entity qopt_body = qopt_root.create_child("QOpt Body");
    qopt_body.transform().set_local_position(fixture.root.transform().global_position());
    qopt_body.add_component(new FEMRigidBodyComponent());
    add_sphere_collider(qopt_body, "QOpt Sphere", Vec3::zero());
    qopt->start();
    fixture.world->start();
    REQUIRE(fixture.world->telemetry().initialized);
    REQUIRE(fixture.base->initialized());
    REQUIRE(qopt->telemetry().initialized);
    qopt->fixed_update(0.002F);
    CHECK(qopt->telemetry().successful_steps == 1U);
    CHECK(qopt->telemetry().contact_count == 0U);
    constexpr int steps = 1500;
    double impulse = 0.0;
    for (int step = 0; step < steps; ++step) {
        fixture.world->fixed_update(0.002F);
        impulse += fixture.world->telemetry().normal_impulse_sum;
    }
    CHECK(fixture.world->telemetry().successful_steps == steps);
    CHECK(impulse > 200.0);
    CHECK(fixture.world->telemetry().active_contact_count >= 4U);
    CHECK(fixture.root.transform().global_position().z > 1.25);

    fixture.servos[0]->position_control_enabled = false;
    fixture.servos[0]->velocity_gain = 0.0;
    fixture.servos[0]->feed_forward_effort = 2.0;
    fixture.motors[0]->maximum_effort = 0.5;
    REQUIRE(fixture.base->set_velocity_local({Vec3::zero(), {0.0, 0.0, 1.5}}));
    fixture.world->fixed_update(0.002F);
    CHECK(fixture.motors[0]->applied_effort() == 0.5);
    CHECK(fixture.motors[0]->saturated());

    bool airborne = false;
    for (int step = 0; step < 100; ++step) {
        fixture.world->fixed_update(0.002F);
        airborne = airborne || fixture.world->telemetry().active_contact_count == 0;
    }
    CHECK(fixture.world->telemetry().initialized);
    CHECK(airborne);
    CHECK(!module.runtime.unload_module(module.id));
    CHECK(module.runtime.last_error().find("active worlds") != std::string::npos);
    fixture.world->fixed_update(0.002F);
    CHECK(fixture.world->telemetry().initialized);
    fixture.scene.destroy();
    REQUIRE(module.runtime.unload_module(module.id));
    CHECK(!physics_world::acquire_world_backend("mujoco"));
    REQUIRE(module.runtime.load_module(module.id));
    StandingRobotScene second = make_standing_robot_scene();
    second.world->backend_id = "mujoco";
    second.world->start();
    second.world->fixed_update(0.002F);
    CHECK(second.world->telemetry().successful_steps == 1U);
    second.scene.destroy();
    CHECK(module.runtime.unload_module(module.id));
}

TEST_CASE("FEM MuJoCo resolves contact between two floating articulations with separate motors") {
    using namespace termin;
    physics_fem::test::MujocoTestModule module;
    register_test_component_types();
    StandingRobotScene first = make_standing_robot_scene({0., 0., 4.});
    first.world->backend_id = "mujoco";
    first.world->gravity = Vec3::zero();

    Entity root = first.scene.create_entity("Second robot");
    root.transform().set_local_position({0., 1.6, 4.});
    auto* articulation = new FEMArticulationComponent();
    articulation->base_mode = static_cast<int>(FEMArticulationBaseMode::Floating);
    root.add_component(articulation);
    auto* base = new FEMRigidBodyComponent();
    root.add_component(base);
    root.add_component(new ColliderComponent());
    Entity hinge = root.create_child("Second hip");
    hinge.add_component(new RotatorComponent());
    auto* motor = new FEMArticulationMotorComponent();
    motor->maximum_effort = .25;
    motor->commanded_effort = .5;
    hinge.add_component(motor);
    Entity link = hinge.create_child("Second leg");
    link.transform().set_local_position({0., 0., -.4});
    link.add_component(new FEMRigidBodyComponent());

    first.world->start();
    REQUIRE(first.world->telemetry().initialized);
    REQUIRE(first.world->initial_model()->articulations.size() == 2U);
    REQUIRE(first.base->set_velocity_local({Vec3::zero(), {0., 2., 0.}}));
    CHECK_LT(base->velocity_local().lin.norm(), 1.e-9);
    first.world->fixed_update(.001F);
    CHECK(motor->applied_effort() == .25);
    CHECK(motor->saturated());
    CHECK_LT(std::abs(first.motors[0]->applied_effort()), 1.e-6);
    double impulse = 0.;
    for (int step = 0; step < 1000; ++step) {
        first.world->fixed_update(.001F);
        impulse += first.world->telemetry().normal_impulse_sum;
    }
    REQUIRE(first.world->telemetry().successful_steps == 1001U);
    CHECK(impulse > .5);
    CHECK(root.transform().global_position().y > 1.9);
    first.scene.destroy();
}

TEST_CASE("FEM MuJoCo constrains world and body hinges alongside the floating robot") {
    using namespace termin;
    physics_fem::test::MujocoTestModule module;
    register_test_component_types();
    StandingRobotScene fixture = make_standing_robot_scene();
    fixture.world->backend_id = "mujoco";

    const Vec3 anchor{5., 0., 4.};
    Entity first = fixture.scene.create_entity("First bob");
    first.transform().set_local_position(anchor + Vec3::unit_x());
    first.add_component(new FEMRigidBodyComponent());
    Entity second = fixture.scene.create_entity("Second bob");
    second.transform().set_local_position(anchor + 2. * Vec3::unit_x());
    second.add_component(new FEMRigidBodyComponent());
    Entity pivot = fixture.scene.create_entity("Pivot");
    pivot.transform().set_local_position(anchor);
    auto* fixed = new FEMFixedJointComponent();
    fixed->body_entity_name = "First bob";
    fixed->joint_axis_in_body = Vec3::unit_y();
    pivot.add_component(fixed);
    Entity link = fixture.scene.create_entity("Link");
    auto* hinge = new FEMRevoluteJointComponent();
    hinge->body_a_entity_name = "First bob";
    hinge->body_b_entity_name = "Second bob";
    hinge->joint_offset_in_body_a = {0.5, 0., 0.};
    hinge->joint_axis_in_body_a = Vec3::unit_y();
    link.add_component(hinge);

    fixture.world->start();
    REQUIRE(fixture.world->telemetry().initialized);
    double max_world_gap = 0.;
    double max_body_gap = 0.;
    double lowest = 4.;
    for (int step = 0; step < 3000; ++step) {
        fixture.world->fixed_update(.001F);
        // Check both ends of each axis so a tilted hinge cannot pass at its midpoint.
        for (double y : {-.5, .5}) {
            const Vec3 pin = first.transform().transform_point({-1., y, 0.});
            const Vec3 left = first.transform().transform_point({.5, y, 0.});
            const Vec3 right = second.transform().transform_point({-.5, y, 0.});
            max_world_gap = std::max(max_world_gap, (pin - (anchor + Vec3{0., y, 0.})).norm());
            max_body_gap = std::max(max_body_gap, (left - right).norm());
        }
        lowest = std::min(lowest, second.transform().global_position().z);
    }
    CHECK(fixture.world->telemetry().successful_steps == 3000U);
    CHECK_LT(max_world_gap, .025);
    CHECK_LT(max_body_gap, .025);
    CHECK_LT(lowest, 2.5);
    CHECK_LT(std::abs(second.transform().global_position().y), .01);
    fixture.scene.destroy();
}

TEST_CASE("FEM MuJoCo drops independent crates onto the ground and the floating robot") {
    using namespace termin;

    physics_fem::test::MujocoTestModule module;
    register_test_component_types();
    StandingRobotScene fixture = make_standing_robot_scene();
    fixture.world->backend_id = "mujoco";

    const auto add_crate = [&fixture](const char* name, Vec3 position) {
        Entity entity = fixture.scene.create_entity(name);
        entity.transform().set_local_position(position);
        auto* body = new FEMRigidBodyComponent();
        body->mass = 0.5;
        body->inertia_diagonal = {0.014, 0.014, 0.014};
        body->linear_damping = 0.25;
        entity.add_component(body);
        Entity shape = entity.create_child("Crate collision box");
        shape.transform().set_local_position({0.04, 0.0, 0.0});
        auto* collider = new ColliderComponent();
        collider->box_size = {0.4, 0.4, 0.4};
        shape.add_component(collider);
        return body;
    };
    auto* floor_crate = add_crate("Floor crate", {2.0, 0.0, 0.9});
    auto* robot_crate = add_crate("Robot crate", {0.0, 0.0, 2.45});

    fixture.world->start();
    REQUIRE(fixture.world->telemetry().initialized);
    REQUIRE(fixture.articulation->initialized());
    REQUIRE(floor_crate->initialized());
    REQUIRE(robot_crate->initialized());
    const Screw3 initial_velocity{{0.0, 0.0, 0.2}, {0.3, 0.0, 0.0}};
    REQUIRE(floor_crate->set_velocity_local(initial_velocity));
    CHECK_LT((floor_crate->velocity_local() - initial_velocity).lin.norm(), 1.0e-12);
    CHECK_LT((floor_crate->velocity_local() - initial_velocity).ang.norm(), 1.0e-12);

    for (int step = 0; step < 100; ++step) {
        fixture.world->fixed_update(0.002F);
    }
    CHECK(floor_crate->entity().transform().global_position().z < 0.8);
    CHECK(robot_crate->entity().transform().global_position().z < 2.35);

    for (int step = 100; step < 1500; ++step) {
        fixture.world->fixed_update(0.002F);
    }
    const auto telemetry = fixture.world->telemetry();
    REQUIRE(telemetry.successful_steps == 1500U);
    CHECK(std::isfinite(telemetry.total_energy));
    CHECK_LT(std::abs(floor_crate->entity().transform().global_position().z - 0.2), 0.015);
    CHECK_LT(floor_crate->velocity_local().lin.norm(), 0.01);
    const Vec3 robot_position = fixture.root.transform().global_position();
    CHECK_GT(robot_position.z, 1.25);
    const Vec3 crate_on_robot = robot_crate->entity().transform().global_position() - robot_position;
    CHECK_LT(std::abs(crate_on_robot.z - 0.4), 0.03);
    CHECK_LT(robot_crate->velocity_local().lin.norm(), 0.02);
    fixture.scene.destroy();
}
#endif

TEST_CASE("FEM floating robot stands on servo-controlled frictional legs") {
    using namespace termin;

    register_test_component_types();
    StandingRobotScene fixture = make_standing_robot_scene();
    fixture.world->start();

    REQUIRE(fixture.articulation->initialized());
    REQUIRE(fixture.base->initialized());
    const FEMPhysicsTelemetry initial = fixture.world->telemetry();
    CHECK(initial.initialized);
    CHECK(initial.body_count == 9U);
    CHECK(initial.articulation_count == 1U);
    CHECK(initial.reduced_dof_count == 14U);
    CHECK(initial.motor_count == 8U);

    bool contact_seen = false;
    double accumulated_friction_work = 0.0;
    double reaction_sum = 0.0;
    constexpr int standing_steps = 2500;
    constexpr int reaction_window = 500;
    for (int step = 0; step < standing_steps; ++step) {
        fixture.world->fixed_update(0.002F);
        const FEMPhysicsTelemetry telemetry = fixture.world->telemetry();
        contact_seen = contact_seen || telemetry.active_contact_count > 0U;
        accumulated_friction_work += telemetry.friction_work;
        if (step >= standing_steps - reaction_window) {
            reaction_sum += telemetry.normal_reaction_sum;
        }
    }

    const Vec3 standing_position = fixture.root.transform().global_position();
    const FEMPhysicsTelemetry standing = fixture.world->telemetry();
    CHECK(standing.successful_steps == standing_steps);
    CHECK(contact_seen);
    CHECK(standing.active_contact_count >= 4U);
    CHECK(standing.sliding_contact_count == 0U);
    CHECK(accumulated_friction_work <= 1.0e-10);
    CHECK(standing_position.z > 1.37);
    CHECK(standing_position.z < 1.67);
    CHECK(std::abs(standing_position.x) < 0.1);
    CHECK(std::abs(standing_position.y) < 0.1);

    CHECK(std::abs(reaction_sum / reaction_window - 11.2 * 9.81) < 0.5);
    CHECK(standing.motor_effort_linf > 0.0);

    for (FEMJointServoComponent* servo : fixture.servos) {
        servo->set_enabled(false);
    }
    constexpr int collapse_survival_steps = 5000;
    const double collapse_height = standing_position.z - 0.25;
    int collapse_steps = 0;
    double minimum_contact_gap = 0.0;
    while (collapse_steps < collapse_survival_steps) {
        fixture.world->fixed_update(0.002F);
        minimum_contact_gap = std::min(minimum_contact_gap, fixture.world->telemetry().minimum_contact_gap);
        ++collapse_steps;
        if (fixture.root.transform().global_position().z < collapse_height) {
            break;
        }
    }
    const Vec3 fallen_position = fixture.root.transform().global_position();
    CHECK(fallen_position.z < collapse_height);

    while (collapse_steps < collapse_survival_steps) {
        fixture.world->fixed_update(0.002F);
        minimum_contact_gap = std::min(minimum_contact_gap, fixture.world->telemetry().minimum_contact_gap);
        ++collapse_steps;
    }
    const FEMPhysicsTelemetry collapsed = fixture.world->telemetry();
    CHECK(collapsed.initialized);
    CHECK(collapsed.successful_steps == standing_steps + collapse_survival_steps);
    CHECK(std::isfinite(minimum_contact_gap));
    CHECK(minimum_contact_gap >= -1.0e-7);

    fixture.scene.destroy();
}

TEST_CASE("FEM floating robot survives an asymmetric high tilted landing") {
    using namespace termin;

    register_test_component_types();
    StandingRobotScene fixture = make_tilted_standing_robot_scene();
    fixture.world->start();

    bool contact_seen = false;
    constexpr int landing_steps = 25000;
    for (int step = 0; step < landing_steps; ++step) {
        fixture.world->fixed_update(0.002F);
        contact_seen = contact_seen || fixture.world->telemetry().active_contact_count > 0U;
    }

    const FEMPhysicsTelemetry telemetry = fixture.world->telemetry();
    const Vec3 position = fixture.root.transform().global_position();
    CHECK(telemetry.initialized);
    CHECK(telemetry.successful_steps == landing_steps);
    CHECK(contact_seen);
    CHECK(std::isfinite(position.x));
    CHECK(std::isfinite(position.y));
    CHECK(std::isfinite(position.z));
    CHECK(position.z > 1.0);

    fixture.scene.destroy();
}

TEST_CASE("FEM floating robot retains contact after disabling servos following a tilted landing") {
    using namespace termin;

    register_test_component_types();
    StandingRobotScene fixture = make_tilted_standing_robot_scene();
    fixture.world->start();

    // Disabling at 20.38 s used to stop the friction projection at step 10440.
    constexpr int servo_off_step = 10190;
    for (int step = 0; step < servo_off_step; ++step) {
        fixture.world->fixed_update(0.002F);
    }
    const auto standing = fixture.world->telemetry();
    REQUIRE(standing.successful_steps == servo_off_step);
    REQUIRE(standing.active_contact_count >= 4U);
    const double standing_height = fixture.root.transform().global_position().z;
    REQUIRE(standing_height > 1.37);
    for (FEMJointServoComponent* servo : fixture.servos) {
        servo->set_enabled(false);
    }

    constexpr int collapse_steps = 5000;
    for (int step = 1; step <= collapse_steps; ++step) {
        fixture.world->fixed_update(0.002F);
        const auto telemetry = fixture.world->telemetry();
        REQUIRE(telemetry.successful_steps == static_cast<std::uint64_t>(servo_off_step + step));
        REQUIRE(std::isfinite(telemetry.total_energy));
        REQUIRE(std::isfinite(telemetry.minimum_contact_gap));
        REQUIRE(telemetry.minimum_contact_gap >= -1.0e-7);
        const Vec3 position = fixture.root.transform().global_position();
        REQUIRE(std::isfinite(position.x));
        REQUIRE(std::isfinite(position.y));
        REQUIRE(std::isfinite(position.z));
        if (step > collapse_steps - 500) {
            REQUIRE(telemetry.active_contact_count > 0U);
            REQUIRE(position.z < standing_height - 0.25);
        }
    }
    fixture.scene.destroy();
}

import gc

import pytest

from termin.bootstrap import bootstrap_player, shutdown_runtime
from termin.kinematic import ArticulationComponent, RotatorComponent
from termin.physics_fem import FEMArticulationComponent, FEMPhysicsWorldComponent, FEMRigidBodyComponent
from termin.robotics import InverseDynamicsHqpController3D, VelocityHqpController3D
from termin.scene import TcScene


@pytest.fixture
def scene():
    bootstrap_player()
    scene = TcScene.create("articulation lifetime")
    try:
        yield scene
    finally:
        if scene.is_alive():
            scene.destroy()
        shutdown_runtime()


def add_joint(parent, name):
    node = parent.create_child(name)
    joint = RotatorComponent()
    node.add_component(joint)
    joint.coordinate_scale = 1.0
    joint.axis = (0.0, 0.0, 1.0)
    return node


def controllers(model):
    return VelocityHqpController3D(model), InverseDynamicsHqpController3D(model, [0], [100.0])


def assert_velocity_works(velocity):
    point = (1.0, 0.0, 0.0)
    result = velocity.solve_point_velocity(0, point, (0.0, 0.1, 0.0), 0.01)
    assert result.ok and result.generalized_velocity == pytest.approx([0.1])


def assert_dynamics_works(dynamics):
    point = (1.0, 0.0, 0.0)
    result = dynamics.solve_point_acceleration(0, point, point, time_step=0.01)
    assert result.ok and result.generalized_acceleration == pytest.approx([0.0])


def assert_controllers_work(velocity, dynamics):
    assert_velocity_works(velocity)
    assert_dynamics_works(dynamics)


def test_kinematic_model_and_controllers_keep_their_own_generation(scene):
    root = scene.create_entity("robot")
    owner = ArticulationComponent()
    root.add_component(owner)
    shoulder = add_joint(root, "shoulder")
    assert owner.rebuild()
    first = owner.articulation
    old_controllers = controllers(first)
    elbow = add_joint(shoulder, "elbow")
    assert owner.rebuild()
    second = owner.articulation
    assert second.unit_names == ["shoulder", "elbow"]
    assert owner.integrate_velocity([0.1, 0.2], 0.1)
    assert second.coordinates == pytest.approx([0.01, 0.02])
    assert first.coordinates == [0.0]
    assert_controllers_work(*old_controllers)

    scene.remove_entity(elbow)
    gc.collect()
    assert not owner.synchronize()
    assert owner.diagnostic == "synchronization-failure"
    scene.remove_entity(shoulder)
    assert not owner.rebuild()
    with pytest.raises(RuntimeError, match="has not been rebuilt"):
        _ = owner.articulation
    scene.destroy()
    assert second.point_position(0, (0.0, 0.0, 0.0)) == pytest.approx((0.0, 0.0, 0.0))
    assert first.unit_names == ["shoulder"]
    del first
    gc.collect()
    assert_controllers_work(*old_controllers)


@pytest.mark.parametrize("legacy", [False, True], ids=["shared", "joint-body"])
def test_fem_controller_survives_rebuild_failure_and_scene_teardown(scene, legacy):
    root = scene.create_entity("robot")
    plant = FEMArticulationComponent()
    root.add_component(plant)
    joint = add_joint(root, "joint")
    if legacy:
        joint.create_child("body").add_component(FEMRigidBodyComponent())
    else:
        owner = ArticulationComponent()
        root.add_component(owner)
        assert owner.rebuild()
    world = FEMPhysicsWorldComponent()
    scene.create_entity("world").add_component(world)
    world.start()
    assert plant.initialized
    first = plant.articulation
    if not legacy:
        assert first is owner.articulation
    old_controllers = controllers(first)
    tip = add_joint(root, "tip")
    if legacy:
        tip.create_child("tip body").add_component(FEMRigidBodyComponent())
    else:
        assert owner.rebuild()
    world.start()
    assert plant.initialized
    second = plant.articulation
    assert second.unit_count == 2 and first.unit_count == 1
    world.fixed_update(0.01)
    assert world.telemetry.successful_steps == 1
    assert_controllers_work(*old_controllers)

    scene.remove_entity(tip)
    scene.remove_entity(joint)
    if not legacy:
        assert not owner.rebuild()
    world.start()
    assert not plant.initialized
    with pytest.raises(RuntimeError, match="not initialized"):
        _ = plant.articulation
    scene.destroy()
    assert second.dof_count == 2
    assert first.unit_names == (["body"] if legacy else ["joint"])
    del first
    gc.collect()
    assert_controllers_work(*old_controllers)


@pytest.mark.parametrize("inverse_dynamics", [False, True], ids=["velocity", "inverse-dynamics"])
def test_controller_alone_retains_the_model_when_a_live_scene_closes(scene, inverse_dynamics):
    root = scene.create_entity("robot")
    owner = ArticulationComponent()
    root.add_component(owner)
    add_joint(root, "shoulder")
    assert owner.rebuild()
    if inverse_dynamics:
        control = InverseDynamicsHqpController3D(owner.articulation, [0], [100.0])
    else:
        control = VelocityHqpController3D(owner.articulation)
    scene.destroy()
    del owner
    gc.collect()
    if inverse_dynamics:
        assert_dynamics_works(control)
    else:
        assert_velocity_works(control)

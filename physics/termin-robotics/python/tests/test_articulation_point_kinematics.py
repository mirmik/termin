import numpy as np
import pytest

from termin.bootstrap import bootstrap_player, shutdown_runtime
from termin.geombase import Pose3, Vec3
from termin.kinematic import ActuatorComponent, RotatorComponent
from termin.physics_fem import (
    FEMArticulationComponent,
    FEMArticulationMotorComponent,
    FEMPhysicsWorldComponent,
    FEMRigidBodyComponent,
)
from termin.scene import TcScene


POINT = (0.32, -0.07, 0.11)
LINK_LENGTH = 0.45
BRANCH_OFFSET = 0.27


def add_link(parent, name, joint, axis, branch_offset):
    joint_entity = parent.create_child(name)
    joint_entity.transform.set_local_position(Vec3(0, branch_offset, 0))
    joint_entity.add_component(joint)
    joint.coordinate_scale = 1.0
    joint.axis = axis
    body = joint_entity.create_child(name + " link")
    body.transform.set_local_position(Vec3(LINK_LENGTH, 0, 0))
    body.add_component(FEMRigidBodyComponent())
    return body


def reference_position(base, q):
    # The queried link is on the positive-Y prismatic branch.
    pose = (
        base
        * Pose3.rotateZ(q[0])
        * Pose3.moveX(LINK_LENGTH)
        * Pose3.moveY(BRANCH_OFFSET)
        * Pose3.moveX(q[1])
        * Pose3.moveX(LINK_LENGTH)
    )
    return np.array(tuple(pose.transform_point(Vec3(*POINT))))


def difference_columns(base, q, floating):
    step = 1e-6
    columns = []
    if floating:
        # Right perturbations at the base origin give its local linear/angular basis.
        for perturb in (Pose3.moveX, Pose3.moveY, Pose3.moveZ, Pose3.rotateX, Pose3.rotateY, Pose3.rotateZ):
            plus = reference_position(base * perturb(step), q)
            minus = reference_position(base * perturb(-step), q)
            columns.append((plus - minus) / (2 * step))
    for delta in np.eye(len(q)) * step:
        plus = reference_position(base, q + delta)
        minus = reference_position(base, q - delta)
        columns.append((plus - minus) / (2 * step))
    return np.column_stack(columns)


@pytest.fixture
def scene():
    bootstrap_player()
    scene = TcScene.create("branched point kinematics")
    try:
        yield scene
    finally:
        scene.destroy()
        shutdown_runtime()


@pytest.mark.parametrize("floating", [False, True], ids=["fixed", "floating"])
def test_point_kinematics_on_branched_physics_articulation(scene, floating):
    root = scene.create_entity("base")
    base = Pose3.translation(0.7, -1.2, 0.4) * Pose3.rotateY(0.64) * Pose3.rotateX(-0.2)
    root.transform.set_local_position(base.lin)
    root.transform.set_local_rotation(base.ang)
    plant = FEMArticulationComponent()
    root.add_component(plant)
    if floating:
        plant.deserialize_data({"base_mode": 1})
        root.add_component(FEMRigidBodyComponent())
    trunk = add_link(root, "trunk", RotatorComponent(), (0, 0, 1), 0.0)
    add_link(trunk, "tip", ActuatorComponent(), (1, 0, 0), BRANCH_OFFSET)
    add_link(trunk, "sibling", RotatorComponent(), (0, 1, 0), -BRANCH_OFFSET)
    motor = FEMArticulationMotorComponent()
    motor.maximum_effort = 5.0
    motor.commanded_effort = 2.0
    scene.find_entity_by_name("trunk").add_component(motor)
    world = FEMPhysicsWorldComponent()
    scene.create_entity("world").add_component(world)
    world.start()
    assert plant.initialized and world.telemetry.initialized
    world.fixed_update(0.01)
    assert world.telemetry.successful_steps == 1
    base = root.transform.global_pose
    model = plant.articulation
    assert model.unit_count == 3
    assert model.unit_names == ["trunk link", "tip link", "sibling link"]
    assert model.dof_count == (9 if floating else 3)
    tip = 1
    q_live = list(model.coordinates)
    v_live = list(model.velocities)
    assert any(abs(v) > 1e-6 for v in v_live)
    live_position = model.point_position(tip, POINT)
    np.testing.assert_allclose(live_position, reference_position(base, q_live), rtol=0, atol=1e-12)
    position, live_jacobian = model.point_kinematics(tip, POINT)
    np.testing.assert_array_equal(position, live_position)
    np.testing.assert_allclose(live_jacobian, difference_columns(base, np.array(q_live), floating), rtol=0, atol=1e-8)

    configurations = (np.array([0.6, -0.13, 0.28]), np.array([-0.43, 0.19, -0.51]))
    for q in configurations:
        position, jacobian = model.point_kinematics(tip, POINT, coordinates=q.tolist())
        assert isinstance(jacobian, np.ndarray)
        assert jacobian.dtype == np.float64 and jacobian.shape == (3, model.dof_count)
        np.testing.assert_allclose(position, reference_position(base, q), rtol=0, atol=1e-12)
        np.testing.assert_array_equal(jacobian[:, -1], 0.0)
        assert model.coordinates == q_live
        assert model.velocities == v_live
        np.testing.assert_array_equal(model.point_position(tip, POINT), live_position)
        _, current_jacobian = model.point_kinematics(tip, POINT, coordinates=None)
        np.testing.assert_array_equal(current_jacobian, live_jacobian)
        # A later native query must not invalidate the previously returned matrix.
        np.testing.assert_allclose(jacobian, difference_columns(base, q, floating), rtol=0, atol=1e-8)

    for invalid_q in ([0.0], [0.0, 0.0, np.nan]):
        with pytest.raises(ValueError):
            model.point_kinematics(tip, POINT, coordinates=invalid_q)
    assert model.coordinates == q_live
    assert model.velocities == v_live
    np.testing.assert_array_equal(model.point_position(tip, POINT), live_position)

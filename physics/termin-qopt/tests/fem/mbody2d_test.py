import numpy as np
import pytest
from numpy.testing import assert_allclose

from termin.fem.dynamic_assembler import DynamicMatrixAssembler
from termin.fem.inertia2d import SpatialInertia2D
from termin.fem.multibody2d_3 import FixedRotationJoint2D, ForceOnBody2D, RevoluteJoint2D, RigidBody2D
from termin.geombase import Vec2
from termin.geombase.pose2 import Pose2
from termin.geombase.screw import Screw2

from .dynamics import advance, solve


@pytest.mark.parametrize("offset", [0., 0.5], ids=["center", "offset"])
def test_gravity_does_not_spin_an_offset_body(offset):
    system = DynamicMatrixAssembler()
    body = RigidBody2D(SpatialInertia2D(2., 1., [offset, 0.]), gravity=[0., -9.81], assembler=system)
    assert body.acceleration_var in system.index_map()

    blocks, solution = solve(system)
    assert {"mass", "load", "stiffness", "damping"} <= blocks.keys()
    assert_allclose(solution, [0., -9.81, 0.], atol=1e-12)


@pytest.mark.parametrize(("mass", "moment", "force", "torque"), [
    pytest.param(3., 2., 6., 0., id="force"),
    pytest.param(4., 8., 0., 16., id="torque"),
])
def test_external_wrench_accelerates_only_the_loaded_axis(mass, moment, force, torque):
    system = DynamicMatrixAssembler()
    body = RigidBody2D(SpatialInertia2D(mass, moment), gravity=[0., 0.], assembler=system)
    ForceOnBody2D(body, Screw2(ang=torque, lin=Vec2(force, 0.)), assembler=system)
    _, solution = solve(system)
    assert_allclose(solution, [force / mass, 0., torque / moment], atol=1e-12)


def _pendulum(system, *, offset=0., gravity=-10.):
    inertia = SpatialInertia2D(5., 5., [offset, 0.])
    body = RigidBody2D(inertia, gravity=[0., gravity], assembler=system)
    body.set_pose(Pose2(lin=Vec2(1. - offset, 0.), ang=0.))
    joint = FixedRotationJoint2D(body, np.zeros(2), system)
    return body, joint


@pytest.mark.parametrize("offset", [0., 0.25], ids=["center", "offset"])
def test_fixed_joint_preserves_angular_acceleration_when_origin_moves(offset):
    system = DynamicMatrixAssembler()
    body, joint = _pendulum(system, offset=offset)
    assert_allclose(joint.radius(), [offset - 1., 0.])
    assert system.total_variables_by_tag("acceleration") == 3
    assert system.total_variables_by_tag("force") == 2
    indices = system.index_maps()
    assert set(indices["acceleration"]) == {body.acceleration_var}
    assert set(indices["force"]) == {joint.internal_force}

    advance(system)
    assert_allclose(body.acceleration_var.value, [0., -5. * (1. - offset), -5.], atol=1e-12)


def test_fixed_joint_with_initial_spin():
    system = DynamicMatrixAssembler()
    body, _ = _pendulum(system, gravity=0.)
    body.velocity_var.set_value([0., 6., 6.])
    _, solution = solve(system)
    acceleration, multipliers, _ = system.sort_results(solution)
    assert_allclose(acceleration, [-36., 0., 0.], atol=1e-12)
    # Current solver output. Its relation to the physical joint force is tracked in #4830.
    assert_allclose(multipliers, [-360., 0.], atol=1e-12)


def test_swing_crosses_the_vertical_without_stretching():
    system = DynamicMatrixAssembler()
    system.time_step = 0.01
    body, _ = _pendulum(system)
    positions = []
    for _ in range(500):
        advance(system)
        positions.append(body.pose().lin.copy())

    trajectory = np.array(positions)
    assert_allclose(np.linalg.norm(trajectory, axis=1), 1., atol=1e-3)
    assert trajectory[:, 0].min() < 0. < trajectory[:, 0].max()


@pytest.mark.parametrize("links", [1, 2], ids=["single", "double"])
def test_pendulum_at_rest_stays_below_the_pivot(links):
    system = DynamicMatrixAssembler()
    bodies = []
    for i in range(links):
        body = RigidBody2D(SpatialInertia2D(6. + 2 * i, 7. + 2 * i), gravity=[0., -9.81],
                           assembler=system, name=f"link{i}")
        body.set_pose(Pose2(lin=Vec2(0., -2. * (i + 1)), ang=0.))
        if i == 0:
            FixedRotationJoint2D(body, np.zeros(2), system)
        else:
            RevoluteJoint2D(bodies[-1], body, np.array([0., -2. * i]), system)
        bodies.append(body)

    advance(system, 20)
    for i, body in enumerate(bodies):
        assert_allclose(body.acceleration_var.value, 0., atol=1e-12)
        assert_allclose(body.velocity_var.value, 0., atol=1e-12)
        assert_allclose(body.pose().lin, [0., -2. * (i + 1)], atol=1e-12)
        assert body.pose().ang == pytest.approx(0., abs=1e-12)

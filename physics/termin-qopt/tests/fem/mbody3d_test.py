import numpy as np
import pytest
from numpy.testing import assert_allclose

from termin.fem.dynamic_assembler import DynamicMatrixAssembler
from termin.fem.inertia3d import SpatialInertia3D
from termin.fem.multibody3d_3 import FixedRotationJoint3D, RevoluteJoint3D, RigidBody3D
from termin.geombase import Pose3, Vec3

from .dynamics import advance, solve


def _body(system, position=(0., 0., 0.), *, mass=1., moments=(1., 1., 1.),
          com=(0., 0., 0.), gravity=-10., name="body"):
    inertia = SpatialInertia3D.from_matrix(mass, np.diag(moments), np.asarray(com))
    body = RigidBody3D(inertia, gravity=[0., 0., gravity], assembler=system, name=name)
    body.set_pose(Pose3(lin=Vec3(np.asarray(position))))
    return body


@pytest.mark.parametrize("com", [(0., 0., 0.), (1.5, 0., 0.), (0., 1.5, 0.)])
def test_gravity_does_not_spin_an_offset_body(com):
    system = DynamicMatrixAssembler()
    body = _body(system, mass=2., com=com, gravity=-9.81)
    assert body.acceleration_var in system.index_map()

    blocks, solution = solve(system)
    assert {"mass", "load", "stiffness", "damping"} <= blocks.keys()
    assert_allclose(solution, [0., 0., -9.81, 0., 0., 0.], atol=1e-12)


@pytest.mark.parametrize("origin", [1., 0.25], ids=["center", "offset"])
def test_fixed_joint_acceleration_and_reaction_are_consistent_at_any_origin(origin):
    system = DynamicMatrixAssembler()
    body = _body(system, [origin, 0., 0.], mass=5., moments=(5., 5., 5.), com=(1. - origin, 0., 0.))
    joint = FixedRotationJoint3D(body, np.zeros(3), system)

    assert_allclose(joint.radius(), [-origin, 0., 0.])
    assert system.total_variables_by_tag("acceleration") == 6
    assert system.total_variables_by_tag("force") == 3
    indices = system.index_maps()
    assert set(indices["acceleration"]) == {body.acceleration_var}
    assert set(indices["force"]) == {joint.internal_force}

    # The mass center stays one meter from the pivot. Only the linear
    # acceleration of the body origin changes as we move that origin.
    _, solution = solve(system)
    assert_allclose(solution, [0., 0., -5. * origin, 0., 5., 0., 0., 0., 25.], atol=1e-12)


def test_free_fall_position_and_velocity():
    system = DynamicMatrixAssembler()
    system.time_step = 0.01
    body = _body(system, [0., 0., 10.])
    advance(system, 20)

    t = 20 * system.time_step
    assert_allclose(body.velocity_var.value, [0., 0., -10. * t, 0., 0., 0.], atol=1e-12)
    # Semi-implicit Euler advances position using the end-of-step velocity.
    assert body.pose().lin[2] == pytest.approx(10. - 5. * t**2, abs=5. * t * system.time_step + 1e-12)


def test_free_translation_keeps_velocity():
    system = DynamicMatrixAssembler()
    body = _body(system, mass=2., gravity=0.)
    body.velocity_var.value[:3] = [1., 2., 3.]
    advance(system, 10)
    assert_allclose(body.velocity_var.value, [1., 2., 3., 0., 0., 0.], atol=1e-12)


@pytest.mark.parametrize("moments", [(1., 1., 1.), (1., 2., 3.)], ids=["isotropic", "anisotropic"])
def test_torque_free_rotation_about_a_principal_axis_is_uniform(moments):
    system = DynamicMatrixAssembler()
    body = _body(system, moments=moments, gravity=0.)
    body.velocity_var.value[5] = 5.
    advance(system, 20)

    # Constant angular velocity fixes both kinetic energy and angular momentum.
    assert_allclose(body.velocity_var.value, [0., 0., 0., 0., 0., 5.], atol=1e-12)
    angle = 5. * 20 * system.time_step
    rotated = body.pose().rotate_vector(Vec3(1., 0., 0.))
    assert_allclose(rotated, [np.cos(angle), np.sin(angle), 0.], atol=1e-10)


def _unit_link(angle):
    return np.array([np.sin(angle), 0., -np.cos(angle)])


def _pendulum_energy(body, moment, resting_depth):
    # Unit mass, isotropic inertia. Measure potential energy from the lowest
    # reachable position so a constant offset cannot hide energy drift.
    velocity = body.velocity_var.value[:3]
    omega = body.velocity_var.value[3:]
    return 0.5 * (velocity @ velocity + moment * (omega @ omega)) + 10. * (body.pose().lin[2] + resting_depth)


@pytest.mark.parametrize("angle", [0.1, 0.3])
def test_pendulum_reaches_opposite_amplitude_and_preserves_energy(angle):
    system = DynamicMatrixAssembler()
    system.time_step = 0.002
    moment = 0.01
    start = _unit_link(angle)
    body = _body(system, start, moments=(moment,) * 3)
    FixedRotationJoint3D(body, np.zeros(3), system)
    initial = _pendulum_energy(body, moment, 1.)

    # Small-angle half period for a unit link, including the body's own inertia.
    half_period = np.pi * np.sqrt((1. + moment) / 10.)
    steps = round(half_period / system.time_step)
    advance(system, steps // 2)
    assert _pendulum_energy(body, moment, 1.) == pytest.approx(initial, rel=0.05)
    advance(system, steps - steps // 2)
    assert body.pose().lin[0] == pytest.approx(-start[0], abs=0.002)


def test_swapping_revolute_joint_bodies_preserves_the_trajectory():
    def trajectory(swap):
        system = DynamicMatrixAssembler()
        system.time_step = 0.001
        first = _body(system, moments=(0.1,) * 3, name="first")
        second = _body(system, [1., 0., 0.], moments=(0.1,) * 3, name="second")
        FixedRotationJoint3D(first, np.zeros(3), system)
        a, b = (second, first) if swap else (first, second)
        RevoluteJoint3D(a, b, np.array([0.5, 0., 0.]), system)
        positions = []
        for _ in range(5):
            advance(system, 20)
            positions.append(second.pose().lin.copy())
        return np.array(positions)

    forward = trajectory(False)
    assert forward[-1, 2] < 0.
    assert_allclose(forward, trajectory(True), atol=1e-6)


@pytest.mark.parametrize(("upper", "lower", "moment", "spin"), [
    pytest.param(_unit_link(0.2), _unit_link(0.1), 0.01, 0., id="inclined"),
    pytest.param([0., 2., 0.], [0., 2., 0.], 0.1, 0., id="horizontal"),
    pytest.param([0., 1.9, -0.6], [0., 1.9, -0.6], 0.1, 0., id="tilted"),
    pytest.param(_unit_link(0.2), _unit_link(0.1), 0.1, 10., id="spinning"),
])
def test_double_pendulum_preserves_link_lengths_and_energy(upper, lower, moment, spin):
    system = DynamicMatrixAssembler()
    system.time_step = 0.001
    first = _body(system, upper, moments=(moment,) * 3, name="first")
    second = _body(system, np.add(upper, lower), moments=(moment,) * 3, name="second")
    FixedRotationJoint3D(first, np.zeros(3), system)
    RevoluteJoint3D(first, second, np.array(upper), system)

    # A common angular velocity about the pivot gives both ends of the joint
    # the same initial velocity.
    omega = np.array([0., spin, 0.])
    for body in (first, second):
        body.velocity_var.value[:3] = np.cross(omega, body.pose().lin)
        body.velocity_var.value[3:] = omega

    length1, length2 = np.linalg.norm(upper), np.linalg.norm(lower)

    def energy():
        return _pendulum_energy(first, moment, length1) + _pendulum_energy(second, moment, length1 + length2)

    initial = energy()
    advance(system, 200)
    assert_allclose(np.linalg.norm(first.pose().lin), length1, atol=1e-5)
    assert_allclose(np.linalg.norm(second.pose().lin - first.pose().lin), length2, atol=1e-5)
    assert energy() == pytest.approx(initial, rel=0.05)

import unittest
from termin.kinematic import KinematicChain3
from termin.kinematic import Rotator3, Actuator3
from termin.geombase import Pose3, Screw3, Vec3
from termin.kinematic import Transform3
import numpy


def _build_rotator_actuator_chain(base_pose=None):
    if base_pose is None:
        base = Transform3()
    else:
        base = Transform3(base_pose)
    rotator = Rotator3(axis=Vec3(0, 0, 1), parent=base)
    actuator = Actuator3(axis=Vec3(1, 0, 0), parent=rotator)
    end_effector = Transform3(parent=actuator.output)
    chain = KinematicChain3(distal=end_effector)
    return base, rotator, actuator, end_effector, chain


class TestKinematicChain3(unittest.TestCase):
    def test_chain_construction(self):
        base, rotator, actuator, end_effector, chain = _build_rotator_actuator_chain()

        self.assertIs(chain.distal, end_effector)
        self.assertIs(chain.proximal, base)
        self.assertEqual(len(chain.kinunits()), 2)  # rotator and actuator

        self.assertIs(chain.kinunits()[0], actuator)
        self.assertIs(chain.kinunits()[1], rotator)

        self.assertIs(chain.units()[0], end_effector)
        self.assertIs(chain.units()[1], actuator.output)
        self.assertIs(chain.units()[2], actuator)
        self.assertIs(chain.units()[3], rotator.output)
        self.assertIs(chain.units()[4], rotator)
        self.assertIs(chain.units()[5], base)

        self.assertEqual(len(chain.units()), 6)  # base, rotator+1, actuator+1, end_effector

    def test_apply_coordinate_changes(self):
        _base, rotator, actuator, _end_effector, chain = _build_rotator_actuator_chain()

        delta_coords = [1.0, numpy.pi / 2]  # Rotate 90 degrees and extend by 1.0
        chain.apply_coordinate_changes(delta_coords)

        self.assertAlmostEqual(rotator.get_coord(), numpy.pi / 2)
        self.assertAlmostEqual(actuator.get_coord(), 1.0)

    def test_sensitivity_twists(self):
        _base, _rotator, _actuator, end_effector, chain = _build_rotator_actuator_chain()

        local_pose = Pose3.translation(0.0, 0.0, 0.0)
        twists = chain.sensitivity_twists(topbody=end_effector, local_pose=local_pose)

        self.assertEqual(len(twists), 2)  # One twist per kinematic unit

        self.assertIsInstance(twists[0], Screw3)  # Actuator twist
        self.assertIsInstance(twists[1], Screw3)  # Rotator twist

        # Check that the twists correspond to the correct axes
        numpy.testing.assert_array_almost_equal(twists[0].lin, numpy.array([1, 0, 0]))
        numpy.testing.assert_array_almost_equal(twists[0].ang, numpy.array([0, 0, 0]))
        numpy.testing.assert_array_almost_equal(twists[1].lin, numpy.array([0, 0, 0]))
        numpy.testing.assert_array_almost_equal(twists[1].ang, numpy.array([0, 0, 1]))

    def test_sensitivity_twists_with_basis(self):
        basis = Pose3.rotateZ(numpy.pi / 2)  # 90 degree rotation around Z
        _base, _rotator, _actuator, end_effector, chain = _build_rotator_actuator_chain(basis)

        local_pose = Pose3.translation(0.0, 0.0, 0.0)
        world_twists = chain.sensitivity_twists(topbody=end_effector, local_pose=local_pose)
        twists = chain.sensitivity_twists(topbody=end_effector, local_pose=local_pose, basis=basis)

        self.assertEqual(len(twists), 2)  # One twist per kinematic unit

        # The base rotation turns the actuator's local +X into world +Y.
        numpy.testing.assert_array_almost_equal(world_twists[0].lin, numpy.array([0, 1, 0]))

        # With the same pose supplied as basis, that world +Y axis is expressed as basis-local +X.
        numpy.testing.assert_array_almost_equal(twists[0].lin, numpy.array([1, 0, 0]))
        numpy.testing.assert_array_almost_equal(twists[0].ang, numpy.array([0, 0, 0]))
        numpy.testing.assert_array_almost_equal(twists[1].lin, numpy.array([0, 0, 0]))
        numpy.testing.assert_array_almost_equal(twists[1].ang, numpy.array([0, 0, 1]))

    def test_sibling_tip_only_responds_to_shared_output_frames(self):
        _, turn, slide, _, chain = _build_rotator_actuator_chain(Pose3.rotateX(0.3))
        turn.set_coord(0.45)
        slide.set_coord(0.8)
        other = Rotator3(axis=Vec3(0, 1, 0), parent=turn)
        other.set_coord(-0.2)
        sensor = Transform3(Pose3.translation(0.7, 0.1, 0), parent=other.output)
        offset = Pose3.translation(0.2, 0, 0.4) * Pose3.rotateZ(0.8)

        def position():
            return numpy.array(tuple((sensor.global_pose() * offset).lin))

        jac = chain.translation_sensitivity_jacobian(sensor, offset)
        for i, unit in enumerate(chain.kinunits()):
            q = unit.get_coord()
            h = 1e-6
            unit.set_coord(q + h)
            high = position()
            unit.set_coord(q - h)
            low = position()
            unit.set_coord(q)
            numpy.testing.assert_allclose(jac[:, i], (high - low) / (2 * h), atol=1e-8)
        numpy.testing.assert_allclose(jac[:, 0], 0)
        self.assertGreater(numpy.linalg.norm(jac[:, 1]), 0.1)
        numpy.testing.assert_allclose(chain.sensitivity_jacobian(sensor, offset)[3:], jac)
        numpy.testing.assert_allclose(
            chain.sensitivity_jacobian(sensor, offset, Pose3.identity()),
            chain.sensitivity_jacobian(sensor, offset),
        )

    def test_input_frame_and_fixed_base_do_not_follow_their_own_joint(self):
        base, turn, slide, _, chain = _build_rotator_actuator_chain()
        numpy.testing.assert_allclose(chain.sensitivity_jacobian(base), numpy.zeros((6, 2)))
        numpy.testing.assert_allclose(chain.sensitivity_jacobian(turn), numpy.zeros((6, 2)))
        numpy.testing.assert_allclose(chain.sensitivity_jacobian(slide)[:, 0], 0)
        numpy.testing.assert_allclose(chain.sensitivity_jacobian(slide.output)[3:, 0], [1, 0, 0])
        # A child fixed to the input bypasses the moving output frame.
        mount = Transform3(Pose3.translation(0, 1, 0), parent=slide)
        numpy.testing.assert_allclose(chain.sensitivity_jacobian(mount)[:, 0], 0)
        numpy.testing.assert_allclose(chain.sensitivity_jacobian(mount)[:, 1], [0, 0, 1, -1, 0, 0])

    def test_rigid_chain_has_no_columns(self):
        base = Transform3()
        tip = Transform3(parent=base)
        chain = KinematicChain3(distal=tip)
        self.assertIs(chain.proximal, base)
        self.assertEqual(chain.sensitivity_twists(), [])
        self.assertEqual(chain.sensitivity_jacobian().shape, (6, 0))
        self.assertEqual(chain.translation_sensitivity_jacobian().shape, (3, 0))
        chain.apply_coordinate_changes([])

    def test_invalid_proximal_is_reported_at_construction(self):
        base, _, _, tip, _ = _build_rotator_actuator_chain()
        with self.assertRaisesRegex(ValueError, "proximal"):
            KinematicChain3(distal=tip, proximal=Transform3(parent=base))

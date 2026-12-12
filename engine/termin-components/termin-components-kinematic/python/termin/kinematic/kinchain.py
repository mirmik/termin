from .kinematic import KinematicTransform3
from termin.geombase import Pose3, Screw3
from .transform import Transform3
import numpy


class KinematicChain3:
    """A class for kinematic chains in 3D space."""
    def __init__(self, distal: Transform3, proximal: Transform3 = None):
        if distal is None:
            raise ValueError("distal must be a transform")
        self.distal = distal
        self.proximal = proximal
        self._chain = self.build_chain()

        if self.proximal is None:
            self.proximal = self._chain[-1]

        self._kinematics = [t for t in self._chain if isinstance(t, KinematicTransform3)]
        if self._kinematics:
            self._kinematics[0].update_kinematic_parent_recursively()

    def __getitem__(self, key):
        return self._kinematics[key]

    def kinunits(self) -> [KinematicTransform3]:
        """Return the list of kinematic units in the chain."""
        return self._kinematics

    def units(self) -> [Transform3]:
        """Return the list of all transform units in the chain."""
        return self._chain

    def build_chain(self):
        """Build the kinematic chain from the distal to the proximal."""
        current = self.distal
        chain = []
        while current is not self.proximal:
            if current is None:
                raise ValueError("proximal must be distal or one of its ancestors")
            chain.append(current)
            current = current.parent

        if self.proximal is not None:
            chain.append(self.proximal)

        return chain

    def apply_coordinate_changes(self, delta_coords: [float]):
        """Apply coordinate changes to the kinematic units in the chain."""
        if len(delta_coords) != len(self._kinematics):
            raise ValueError("Length of delta_coords must match number of kinematic units in the chain.")

        for kinunit, delta in zip(self._kinematics, delta_coords, strict=True):
            current_coord = kinunit.get_coord()
            kinunit.set_coord(current_coord + delta)

    def sensitivity_twists(
        self, topbody: Transform3 = None, local_pose: Pose3 = None, basis: Pose3 = None
    ) -> list[Screw3]:
        """Зависимость скорости точки от координат цепи, от конца к основанию.

        Точка задана началом local_pose в topbody (по умолчанию distal).
        Компоненты скорости выражены в мировых осях или в осях basis.
        Положение начала basis на выбор точки не влияет.
        """
        if topbody is None:
            topbody = self.distal
        target = topbody.global_pose()
        if local_pose is not None:
            target = target * local_pose

        # A joint can carry the target even when it lies on a different branch
        # of this chain. Only descendants of the moving output follow the joint.
        frames = set()
        current = topbody
        while current is not None:
            frames.add(current)
            current = current.parent

        senses = []
        for link in self._kinematics:
            twists = link.senses()
            if link.output not in frames:
                senses.extend(Screw3() for _ in twists)
                continue

            output = link.output.global_pose()
            radius = output.inverse_transform_point(target.lin)
            for twist in twists:
                velocity = twist.velocity_at_offset(radius).rotated_by(output.ang)
                if basis is not None:
                    velocity = velocity.inverse_rotated_by(basis.ang)
                senses.append(velocity)
        return senses

    def sensitivity_jacobian(self, body=None, local=None, basis=None):
        """Вернуть матрицу Якоби выхода по координатам в виде numpy массива 6xN"""
        if local is None:
            local = Pose3.identity()

        sens = self.sensitivity_twists(body, local, basis)
        jacobian = numpy.zeros((6, len(sens)))

        for i in range(len(sens)):
            wsens = sens[i].ang
            vsens = sens[i].lin

            jacobian[0:3, i] = wsens
            jacobian[3:6, i] = vsens

        return jacobian

    def translation_sensitivity_jacobian(self, body=None, local=None, basis=None):
        """Вернуть матрицу Якоби трансляции выхода по координатам в виде numpy массива 3xN"""
        if local is None:
            local = Pose3.identity()

        sens = self.sensitivity_twists(body, local, basis)
        jacobian = numpy.zeros((3, len(sens)))

        for i in range(len(sens)):
            vsens = sens[i].lin
            jacobian[0:3, i] = vsens

        return jacobian

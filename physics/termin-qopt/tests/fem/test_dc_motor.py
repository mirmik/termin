import numpy as np
from termin.fem import DCMotor
from termin.fem.dynamic_assembler import DynamicMatrixAssembler
from termin.fem.electrical_2 import CurrentSource, ElectricalNode, Ground
from termin.fem.inertia2d import SpatialInertia2D
from termin.fem.multibody2d_3 import RigidBody2D


def test_rotor_emf_and_torque_with_prescribed_current():
    system = DynamicMatrixAssembler()
    rotor = RigidBody2D(SpatialInertia2D(1.0, 0.25), gravity=[0, 0], assembler=system)
    rotor.velocity_var.set_value(np.array([0.0, 0.0, 4.0]))

    a, b = ElectricalNode("A"), ElectricalNode("B")
    Ground(b, assembler=system)
    CurrentSource(a, b, 2.0, assembler=system)
    DCMotor(a, b, rotor, k_e=0.5, k_t=0.5, assembler=system)

    blocks = system.assemble_electromechanic_domain()
    matrix, rhs, names = system.assemble_extended_system_for_electromechanic(blocks)
    solution = np.linalg.solve(matrix, rhs)
    assert names[:4] == ["B", "A", "lambda_ground", "i_motor"]
    # B is grounded. The rotor produces 2 V and receives 1 N·m.
    np.testing.assert_allclose(solution, [0, 2, 0, 2, 0, 0, 4], atol=1e-12)

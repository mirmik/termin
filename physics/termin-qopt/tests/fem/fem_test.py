import numpy as np
import pytest
from numpy.testing import assert_allclose

from termin.fem.assembler import (
    BilinearContribution,
    ConstraintContribution,
    Contribution,
    LoadContribution,
    MatrixAssembler,
    conductance_element,
    spring_element,
)


def _spring_chain(stiffnesses, *, penalty=1e10):
    system = MatrixAssembler()
    nodes = [system.add_variable(f"u{i}") for i in range(len(stiffnesses) + 1)]
    for i, stiffness in enumerate(stiffnesses):
        system.add_contribution(spring_element(nodes[i], nodes[i + 1], stiffness))
    if penalty is not None:
        system.add_contribution(ConstraintContribution(nodes[0], value=0., penalty=penalty))
    return system, nodes


@pytest.mark.parametrize(("stiffnesses", "loaded", "force"), [
    pytest.param([500.], 1, 50., id="single"),
    pytest.param([1000., 2000.], 1, 100., id="free-tail"),
    pytest.param([1000., 2000.], 2, 100., id="series"),
])
def test_spring_chain_transmits_load_only_between_anchor_and_loaded_node(stiffnesses, loaded, force):
    system, nodes = _spring_chain(stiffnesses)
    system.add_contribution(LoadContribution(nodes[loaded], load=force))
    solution = system.solve_stiffness_problem(check_conditioning=False)

    assert_allclose([node.value for node in nodes], solution, atol=1e-12)
    assert solution[0] == pytest.approx(0., abs=1e-6)
    forces = stiffnesses * np.diff(solution)
    assert_allclose(forces[:loaded], force, atol=1e-8)
    assert_allclose(forces[loaded:], 0., atol=1e-8)


def test_voltage_divider():
    system = MatrixAssembler()
    high, mid, ground = [system.add_variable(name) for name in ("high", "mid", "ground")]
    r1, r2 = 1000., 2000.
    system.add_contribution(conductance_element(high, mid, 1. / r1))
    system.add_contribution(conductance_element(mid, ground, 1. / r2))
    system.add_contribution(ConstraintContribution(high, value=5.))
    system.add_contribution(ConstraintContribution(ground, value=0.))
    solution = system.solve_stiffness_problem(check_conditioning=False)
    assert_allclose(solution, [5., 5. * r2 / (r1 + r2), 0.], atol=1e-6)


def test_constraints_prescribe_both_ends_of_a_spring():
    system, (left, right) = _spring_chain([100.], penalty=None)
    system.add_contribution(ConstraintContribution(left, value=1.))
    system.add_contribution(ConstraintContribution(right, value=3.))
    assert_allclose(system.solve_stiffness_problem(), [1., 3.], atol=1e-6)


@pytest.mark.parametrize(("stiffness", "load"), [
    pytest.param([1000., 1000.], [100., 50.], id="isotropic"),
    pytest.param([1000., 500.], [100., 100.], id="anisotropic"),
    pytest.param([1000.] * 3, [100., 200., 300.], id="three-axes"),
])
def test_vector_spring_responds_independently_on_each_axis(stiffness, load):
    system = MatrixAssembler()
    fixed = system.add_variable("fixed", size=len(load))
    free = system.add_variable("free", size=len(load))
    k = np.diag(stiffness)
    system.add_contribution(BilinearContribution([fixed, free], np.block([[k, -k], [-k, k]])))
    for axis in range(len(load)):
        system.add_contribution(ConstraintContribution(fixed, value=0., component=axis))
    system.add_contribution(LoadContribution(free, load=load))

    system.solve_stiffness_problem(check_conditioning=False)
    assert_allclose(fixed.value, np.zeros(len(load)), atol=1e-6)
    assert_allclose(free.value, np.divide(load, stiffness), atol=1e-6)


def test_solution_splits_at_variable_boundaries():
    system = MatrixAssembler()
    scalar, pair, triple = [system.add_variable(f"u{n}", size=n) for n in (1, 2, 3)]
    assert system.index_map() == {scalar: [0], pair: [1, 2], triple: [3, 4, 5]}
    system.set_solution_to_variables(np.arange(1., 7.))
    assert isinstance(scalar.value, (float, np.floating))
    assert scalar.value == 1.
    assert isinstance(pair.value, np.ndarray)
    assert isinstance(triple.value, np.ndarray)
    assert_allclose(pair.value, [2., 3.])
    assert_allclose(triple.value, [4., 5., 6.])


class _Oscillator(Contribution):
    """Single degree of freedom with 2 x'' + 3 x' + 5 x = 23."""

    def contribute_to_mass(self, matrix, index_map):
        matrix[0, 0] += 2.

    def contribute_to_damping(self, matrix, index_map):
        matrix[0, 0] += 3.

    def contribute_to_stiffness(self, matrix, index_map):
        matrix[0, 0] += 5.

    def contribute_to_load(self, rhs, index_map):
        rhs[0] += 23.


def test_dynamic_solution_updates_acceleration_with_velocity_and_position():
    system = MatrixAssembler()
    q = system.add_variable("q")
    system.add_contribution(_Oscillator([q]))
    for velocity, position, expected in [(4., 1., 3.), (1., 2., 5.)]:
        acceleration = system.solve_Adxx_Cdx_Kx_b(x_dot=np.array([velocity]), x=np.array([position]))
        assert_allclose(acceleration, [expected])
        assert q.value == pytest.approx(expected)


def test_anchored_chain_has_symmetric_positive_definite_stiffness(capsys):
    system, _ = _spring_chain([1000.] * 3, penalty=1e8)
    stiffness, _ = system.assemble()
    assert_allclose(stiffness, stiffness.T)

    info = system.diagnose_matrix()
    assert info["is_symmetric"]
    assert info["rank"] == info["expected_rank"] == 4
    assert info["is_full_rank"]
    assert info["is_positive_definite"]
    assert info["min_eigenvalue"] > 0
    assert info["condition_number"] < 1e10
    assert info["quality"] in {"excellent", "good", "acceptable"}

    system.print_diagnose()
    output = capsys.readouterr().out
    assert "Current rank: 4" in output
    assert info["quality"] in output


def test_unanchored_chain_loses_one_degree_of_rank():
    system, nodes = _spring_chain([1000., 1000.], penalty=None)
    system.add_contribution(LoadContribution(nodes[1], load=100.))
    info = system.diagnose_matrix()
    assert not info["is_full_rank"]
    assert info["rank"] == info["expected_rank"] - 1
    with pytest.raises(RuntimeError, match="use_least_squares"):
        system.solve_stiffness_problem(check_conditioning=False)


def test_excessive_penalty_warns_about_conditioning():
    system, nodes = _spring_chain([1000.], penalty=1e15)
    system.add_contribution(LoadContribution(nodes[1], load=100.))
    with pytest.warns(RuntimeWarning, match=r"cond\(A\)"):
        system.solve_stiffness_problem()


@pytest.mark.parametrize("penalty", [1e8, 1e10, 1e12])
def test_penalty_controls_anchor_drift_but_not_spring_extension(penalty):
    system, (fixed, free) = _spring_chain([1000.], penalty=penalty)
    system.add_contribution(LoadContribution(free, load=100.))
    system.solve_stiffness_problem(check_conditioning=False)
    assert fixed.value == pytest.approx(100. / penalty)
    assert free.value - fixed.value == pytest.approx(0.1)


def test_least_squares_recovers_the_loaded_spring_solution():
    system, (_, free) = _spring_chain([1000.])
    system.add_contribution(LoadContribution(free, load=100.))
    solution = system.solve_stiffness_problem(use_least_squares=True, check_conditioning=False)
    assert_allclose(solution, [0., 0.1], atol=1e-6)

import numpy as np
import pytest

from termin.linalg.solve import QPIterationLimitError

from termin.robot.hqsolver import (
    HQPSolver,
    Level,
    QuadraticTask,
    EqualityConstraint,
    InequalityConstraint
)

from termin.linalg.subspaces import nullspace_basis


def test_hqp_propagates_unfinished_level():
    # Each iteration adds one upper bound. The 50th still needs a re-solve.
    solver = HQPSolver(n_vars=50)
    level = Level(0)
    level.add_task(QuadraticTask(np.eye(50), np.ones(50)))
    level.add_inequality(InequalityConstraint(np.eye(50), np.zeros(50)))
    solver.add_level(level)
    with pytest.raises(QPIterationLimitError):
        solver.solve()


@pytest.mark.parametrize("with_task", [False, True])
def test_hqp_inherits_upper_bound(with_task):
    n = 2 if with_task else 1
    solver = HQPSolver(n)
    high = Level(0)
    high.add_inequality(InequalityConstraint(np.eye(n)[:1], np.ones(1)))
    if with_task:
        high.add_task(QuadraticTask(np.array([[0., 1.]]), np.zeros(1)))
    low = Level(1)
    low.add_task(QuadraticTask(np.eye(n), np.full(n, 3.)))
    solver.add_level(high)
    solver.add_level(low)
    np.testing.assert_allclose(solver.solve(), [1., 0.] if with_task else [1.], atol=1e-7)


def test_hqp_can_leave_an_active_bound_towards_the_interior():
    solver = HQPSolver(1)
    high = Level(0)
    high.add_inequality(InequalityConstraint(np.eye(1), np.ones(1)))
    low = Level(1)
    low.add_task(QuadraticTask(np.eye(1), np.array([0.25])))
    solver.add_level(high)
    solver.add_level(low)
    np.testing.assert_allclose(solver.solve(x0=np.array([3.])), [0.25])


def test_hqp_reprojects_all_bounds_at_each_new_origin():
    solver = HQPSolver(2)
    high = Level(0)
    high.add_inequality(InequalityConstraint(np.array([[1., 1.]]), np.array([4.])))
    middle = Level(1)
    middle.add_task(QuadraticTask(np.array([[0., 1.]]), np.array([2.])))
    middle.add_inequality(InequalityConstraint(np.array([[-1., 0.]]), np.array([-1.])))
    low = Level(2)
    target = QuadraticTask(np.array([[1., 0.]]), np.array([5.]))
    low.add_task(target)
    for level in (high, middle, low):
        solver.add_level(level)
    np.testing.assert_allclose(solver.solve(), [2., 2.])
    target.v[:] = 0.
    np.testing.assert_allclose(solver.solve(), [1., 2.])


@pytest.mark.parametrize("fixed", [False, True])
def test_hqp_rejects_lower_equality_incompatible_with_inherited_bound(fixed):
    solver = HQPSolver(1)
    high = Level(0)
    high.add_inequality(InequalityConstraint(np.eye(1), np.ones(1)))
    if fixed:
        high.add_task(QuadraticTask(np.eye(1), np.ones(1)))
    low = Level(1)
    low.add_equality(EqualityConstraint(np.eye(1), np.array([3.])))
    solver.add_level(high)
    solver.add_level(low)
    with pytest.raises(RuntimeError, match="priority 1"):
        solver.solve()

# -------------------------------------------------------------
# ТЕСТ 1: ПРОСТАЯ QP (ОДИН УРОВЕНЬ)
# -------------------------------------------------------------

def test_hqp_single_level_basic():
    solver = HQPSolver(n_vars=2)

    lvl = Level(priority=0)
    J = np.eye(2)
    v = np.array([1., 2.])
    lvl.add_task(QuadraticTask(J, v))
    solver.add_level(lvl)

    x = solver.solve()

    # Ожидаем x = v (минимум ||x - v||^2)
    assert np.allclose(x, [1., 2.], atol=1e-7)


# -------------------------------------------------------------
# ТЕСТ 2: ПОЛНОРАНГОВЫЙ ПЕРВЫЙ УРОВЕНЬ НЕ ОСТАВЛЯЕТ СВОБОДЫ
# -------------------------------------------------------------

def test_hqp_lower_priority_ignored_when_no_nullspace_remains():
    solver = HQPSolver(n_vars=2)

    # Level 0: тянем x → [1, 0]
    lvl0 = Level(priority=0)
    lvl0.add_task(QuadraticTask(np.eye(2), np.array([1., 0.])))
    solver.add_level(lvl0)

    # Level 1 хочет изменить x2, но nullspace первого уровня пуст.
    lvl1 = Level(priority=1)
    lvl1.add_task(QuadraticTask(np.eye(2), np.array([1., 5.])))
    solver.add_level(lvl1)

    x = solver.solve()

    assert abs(x[0] - 1.0) < 1e-7   # не нарушено первым уровнем
    assert abs(x[1] - 0.0) < 1e-7   # второй уровень не может изменить x2

# -------------------------------------------------------------
# ТЕСТ 2.2: ДВА УРОВНЯ, ВТОРОЙ РАБОТАЕТ В NULLSPACE ПЕРВОГО
# -------------------------------------------------------------

def test_hqp_two_levels_nullspace():
    solver = HQPSolver(n_vars=4)

    # Level 0: Теперь делаем невырожденный nullspace
    lvl0 = Level(priority=0)

    J = np.array([
        [1,0,0,0],
        [0,1,0,0],
        [0,0,1,1.1],
    ])

    lvl0.add_task(QuadraticTask(J, np.array([1., 0., 0.])))
    solver.add_level(lvl0)

    # Level 1: x → [1, 5], но только в nullspace первого уровня
    lvl1 = Level(priority=1)
    lvl1.add_task(QuadraticTask(np.eye(4), np.array([1., 5., -2., 2.])))
    solver.add_level(lvl1)

    x = solver.solve()

    assert abs(x[0] - 1.0) < 1e-7   # не нарушено первым уровнем
    assert abs(x[1] - 0.0) < 1e-7   # второй уровень не может изменить x2
    assert abs(x[2] + 1.1 * x[3]) < 1e-7  # сохраняем ограничение первого уровня

    N = nullspace_basis(J)
    x0 = np.array([1., 0., 0., 0.])
    x_des = np.array([1., 5., -2., 2.])
    z = N.T @ (x_des - x0)
    x_expected = x0 + N @ z
    assert np.allclose(x, x_expected, atol=1e-7)


# -------------------------------------------------------------
# ТЕСТ 3: РАВЕНСТВО НА УРОВНЕ HQP
# -------------------------------------------------------------

def test_hqp_equality_constraint():
    solver = HQPSolver(n_vars=2)

    lvl = Level(priority=0)
    lvl.add_task(QuadraticTask(np.eye(2), np.array([2., 2.])))
    lvl.add_equality(EqualityConstraint(
        A=np.array([[1., 1.]]),
        b=np.array([1.])
    ))
    solver.add_level(lvl)

    x = solver.solve()

    # Аналитически: минимум при x1 + x2 = 1 это x1 = x2 = 0.5
    assert np.allclose(x, [0.5, 0.5], atol=1e-7)


# -------------------------------------------------------------
# ТЕСТ 4: НЕРАВЕНСТВО (ACTIVE SET ВНУТРИ HQP)
# -------------------------------------------------------------

def test_hqp_inequality_constraint():
    solver = HQPSolver(n_vars=1)

    lvl = Level(priority=0)
    lvl.add_task(QuadraticTask(np.array([[1.]]), np.array([1.])))
    lvl.add_inequality(InequalityConstraint(
        C=np.array([[1.]]),
        d=np.array([0.5])
    ))
    solver.add_level(lvl)

    x = solver.solve()

    # Минимум при ограничении x ≤ 0.5
    assert abs(x[0] - 0.5) < 1e-7


# -------------------------------------------------------------
# ТЕСТ 5: КОМБИНАЦИЯ ЗАДАЧ С NULLSPACE И НЕРАВЕНСТВАМИ
# -------------------------------------------------------------

def test_hqp_full_logic_with_constraints():
    solver = HQPSolver(n_vars=2)

    # Level 0: фиксируем x1 = 1, оставляем свободу по x2
    lvl0 = Level(priority=0)
    lvl0.add_task(QuadraticTask(
        J=np.array([[1., 0.]]),   # фиксируем только x1
        v=np.array([1.])
    ))
    solver.add_level(lvl0)

    # Level 1: хотим x → [1,10], но ограничение x2 <= 3
    lvl1 = Level(priority=1)
    lvl1.add_task(QuadraticTask(np.eye(2), np.array([1., 10.])))
    lvl1.add_inequality(InequalityConstraint(
        C=np.array([[0., 1.]]),   # x2 <= 3
        d=np.array([3.])
    ))
    solver.add_level(lvl1)

    x = solver.solve()

    # Первый уровень: x1 = 1
    assert abs(x[0] - 1) < 1e-7

    # Второй уровень: двигаем только x2 → ограничение даёт x2 = 3
    assert abs(x[1] - 3) < 1e-7

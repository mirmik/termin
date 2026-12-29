import numpy as np
import pytest
from numpy.testing import assert_allclose

from termin.linalg.subspaces import (
    affine_projector,
    colspace_basis,
    colspace_projector,
    gram_schmidt,
    is_in_subspace,
    is_projector,
    left_nullspace_basis,
    left_nullspace_projector,
    nullspace_basis,
    nullspace_basis_qr,
    nullspace_basis_svd,
    nullspace_projector,
    orthogonal_complement,
    orthogonalize,
    orthogonalize_svd,
    projector_basis,
    rowspace_basis,
    rowspace_projector,
    subspace_dimension,
    subspace_intersection,
    subspace_projector,
    vector_projector,
)


def _assert_projector(projector, dimension):
    assert_allclose(projector @ projector, projector, atol=1e-10)
    assert_allclose(projector.conj().T, projector, atol=1e-10)
    assert_allclose(np.trace(projector), dimension, atol=1e-10, rtol=0)
    assert subspace_dimension(projector) == dimension
    assert is_projector(projector)


def _assert_basis(basis, projector, dimension):
    # Compare spans, since signs and rotations within a basis are arbitrary.
    assert basis.shape == (projector.shape[0], dimension)
    assert_allclose(basis.conj().T @ basis, np.eye(dimension), atol=1e-10)
    assert_allclose(basis @ basis.conj().T, projector, atol=1e-10)


@pytest.mark.parametrize(("matrix", "rank"), [
    pytest.param(np.eye(3), 3, id="invertible"),
    pytest.param(np.zeros((2, 4)), 0, id="zero"),
    pytest.param(np.array([[1, 2, 3], [4, 5, 6]]), 2, id="wide-integer"),
    pytest.param(np.array([[1., 2.], [3., 4.], [5., 6.]]), 2, id="tall"),
    pytest.param(np.array([[1., 2., 3., 4.], [2., 4., 6., 8.]]), 1, id="collinear"),
    pytest.param(np.array([[1., 2., 3.], [4., 5., 6.], [7., 8., 9.]]), 2, id="singular"),
    pytest.param(np.array([[1, 1j, 2], [1j, -1, 2j]]), 1, id="complex"),
])
def test_four_fundamental_subspaces(matrix, rank):
    m, n = matrix.shape
    rows = rowspace_projector(matrix)
    cols = colspace_projector(matrix)
    kernel = nullspace_projector(matrix)
    left_kernel = left_nullspace_projector(matrix)

    _assert_basis(rowspace_basis(matrix), rows, rank)
    _assert_basis(colspace_basis(matrix), cols, rank)
    _assert_basis(nullspace_basis(matrix), kernel, n - rank)
    _assert_basis(left_nullspace_basis(matrix), left_kernel, m - rank)

    for image, complement, size in [(rows, kernel, n), (cols, left_kernel, m)]:
        _assert_projector(image, rank)
        _assert_projector(complement, size - rank)
        assert_allclose(image + complement, np.eye(size), atol=1e-10)
        assert_allclose(image @ complement, 0, atol=1e-10)

    assert_allclose(matrix @ kernel, 0, atol=1e-10)
    assert_allclose(left_kernel @ matrix, 0, atol=1e-10)
    assert_allclose(left_kernel, nullspace_projector(matrix.conj().T), atol=1e-10)


@pytest.mark.parametrize("dtype", [np.float32, np.float64, np.complex128])
def test_nullspace_projector_preserves_input_precision(dtype):
    assert nullspace_projector(np.eye(2, dtype=dtype)).dtype == dtype


def test_rank_tolerance_moves_a_direction_between_rowspace_and_kernel():
    matrix = np.diag([10., 1e-4])
    assert rowspace_basis(matrix, rtol=1e-10).shape == (2, 2)
    assert nullspace_basis(matrix, rtol=1e-10).shape == (2, 0)
    _assert_basis(rowspace_basis(matrix, rtol=1e-3), np.diag([1., 0.]), 1)
    _assert_basis(nullspace_basis(matrix, rtol=1e-3), np.diag([0., 1.]), 1)


@pytest.mark.parametrize("matrix", [
    pytest.param(np.array([[1., 2., 3.], [0., 1., 4.]]), id="full-row-rank"),
    pytest.param(np.array([[1., 2., 3.], [2., 4., 6.]]), id="dependent-rows"),
    pytest.param(np.array([[0., 0., 0.], [0., 1., 0.]]), id="leading-zero-row"),
    pytest.param(np.array([[1., 1j]]), id="complex"),
])
def test_qr_and_svd_span_the_same_kernel(matrix):
    svd = nullspace_basis_svd(matrix)
    qr = nullspace_basis_qr(matrix)
    assert_allclose(matrix @ qr, 0, atol=1e-10)
    _assert_basis(qr, svd @ svd.conj().T, svd.shape[1])
    assert_allclose(nullspace_basis(matrix, method="qr"), qr, atol=1e-10)


def test_hqp_restricted_directions_stay_in_the_jacobian_kernel():
    jacobian = np.array([[1., -1., 0.], [0., 0., 1.]])
    free = np.array([[1., 0.], [0., 1.], [0., 0.]])
    directions = free @ nullspace_basis_qr(jacobian @ free)
    _assert_basis(directions, vector_projector([1., 1., 0.]), 1)
    assert_allclose(jacobian @ directions, 0, atol=1e-10)


def test_nullspace_rejects_unknown_method():
    with pytest.raises(ValueError, match="foo"):
        nullspace_basis(np.eye(2), method="foo")


X, Y, Z = np.eye(3)


@pytest.mark.parametrize("vector", [X, X + Y + Z, X + 1j * Y], ids=["axis", "diagonal", "complex"])
def test_line_projection_is_independent_of_scale_and_input_shape(vector):
    projector = vector_projector(vector)
    _assert_projector(projector, 1)
    assert_allclose(projector @ vector, vector, atol=1e-10)
    assert_allclose(vector_projector(5 * vector[:, None]), projector, atol=1e-10)
    assert_allclose(subspace_projector(vector), projector, atol=1e-10)


def test_zero_vector_does_not_define_a_line():
    with pytest.raises(ValueError):
        vector_projector(np.zeros(3))


@pytest.mark.parametrize(("vectors", "rank"), [
    pytest.param([3 * X + 4 * Y], 1, id="line"),
    pytest.param([X, Y, Z], 3, id="full-space"),
    pytest.param([X, 2 * X, 3 * X], 1, id="collinear"),
    pytest.param([X, Y, X + Y], 2, id="redundant"),
    pytest.param([X + Y, Y + Z], 2, id="oblique-plane"),
    pytest.param([X + 1j * Y, Z], 2, id="complex-plane"),
    pytest.param([X, np.zeros(3)], 1, id="zero-vector"),
    pytest.param(np.zeros((2, 3)), 0, id="zero-space"),
    pytest.param(np.eye(4)[:3], 3, id="hyperplane"),
])
def test_projector_and_orthonormal_bases_preserve_the_given_span(vectors, rank):
    projector = subspace_projector(*vectors)
    _assert_projector(projector, rank)
    inputs = np.column_stack(vectors)
    assert_allclose(projector @ inputs, inputs, atol=1e-10)
    _assert_basis(projector_basis(projector), projector, rank)
    _assert_basis(gram_schmidt(*vectors), projector, rank)
    _assert_basis(orthogonalize_svd(*vectors), projector, rank)


def test_orthogonalize_defaults_to_svd_and_gram_schmidt_keeps_first_direction():
    first = 3 * X + 4 * Y
    second = X + Z
    svd = orthogonalize_svd(first, second)
    assert_allclose(orthogonalize(first, second), svd, atol=1e-10)
    assert_allclose(orthogonalize(first, second, method="svd"), svd, atol=1e-10)

    basis = orthogonalize(first, second, method="gram_schmidt")
    assert_allclose(basis[:, 0], first / np.linalg.norm(first), atol=1e-10)
    _assert_basis(basis, svd @ svd.T, 2)


@pytest.mark.parametrize("operation", [orthogonalize, subspace_projector])
def test_span_requires_at_least_one_vector(operation):
    with pytest.raises(ValueError):
        operation()


def test_orthogonal_complement_projects_onto_plane_normal():
    first, second = X - Y, X + Y - 2 * Z
    plane = subspace_projector(first, second)
    normal = orthogonal_complement(plane)
    _assert_projector(normal, 1)
    assert is_in_subspace(2 * first + 3 * second, plane)
    assert_allclose(normal, vector_projector(X + Y + Z), atol=1e-10)
    assert_allclose(orthogonal_complement(normal), plane, atol=1e-10)
    assert_allclose(normal @ plane, 0, atol=1e-10)
    assert_allclose(subspace_projector(5 * first, 10 * second), plane, atol=1e-10)


def test_subspace_membership_uses_distance_to_the_projected_point():
    plane = subspace_projector(X, Y)
    point = np.array([3., 4., 5.])
    projected = plane @ point
    assert_allclose(projected, [3., 4., 0.], atol=1e-10)
    assert is_in_subspace(projected, plane)
    assert is_in_subspace(np.zeros(3), plane)
    assert not is_in_subspace(Z, plane)
    assert not is_in_subspace(point, plane)
    assert is_in_subspace(point, plane, tol=5.1)
    assert not is_in_subspace(point, plane, tol=4.9)


@pytest.mark.parametrize("matrix", [
    pytest.param(np.eye(3, 2), id="non-square"),
    pytest.param(np.diag([0., 0.5]), id="non-idempotent"),
    pytest.param(np.array([[1, 1], [0, 0]]), id="non-hermitian"),
    pytest.param(np.array([[0., -1.], [1., 0.]]), id="rotation"),
])
def test_is_projector_rejects_invalid_matrices(matrix):
    assert not is_projector(matrix)


def test_projector_tolerance_controls_near_idempotent_matrices():
    matrix = np.diag([1., 1e-8])
    assert is_projector(matrix, tol=1e-6)
    assert not is_projector(matrix, tol=1e-10)


@pytest.mark.parametrize(("first", "second", "expected"), [
    pytest.param([X, Y], [X, Z], [X], id="coordinate-planes"),
    pytest.param([X], [Y], [], id="orthogonal-lines"),
    pytest.param([X + Y], [X + Z], [], id="oblique-lines"),
    pytest.param([X], [X, Y], [X], id="contained-line"),
    pytest.param([X + Y, Y + Z], [X + Z, X + Y], [X + Y], id="oblique-planes"),
    pytest.param([X, Y], [X - Y, X + Y - 2 * Z], [X - Y], id="diagonal"),
    pytest.param([X + Y, Z], [X + Y, Z], [X + Y, Z], id="self"),
])
def test_intersection_is_symmetric_and_projects_onto_the_common_span(first, second, expected):
    left, right = subspace_projector(*first), subspace_projector(*second)
    intersection = subspace_intersection(left, right)
    _assert_projector(intersection, len(expected))
    target = subspace_projector(*expected) if expected else np.zeros_like(intersection)
    assert_allclose(intersection, target, atol=1e-10)
    assert_allclose(subspace_intersection(right, left), target, atol=1e-10)


def test_three_coordinate_planes_intersect_at_the_origin():
    line = subspace_intersection(subspace_projector(X, Y), subspace_projector(X, Z))
    assert_allclose(subspace_intersection(line, subspace_projector(Y, Z)), 0, atol=1e-10)


@pytest.mark.parametrize(("constraints", "expected"), [
    pytest.param([Z], [2., 3., 1.], id="plane"),
    pytest.param([Z, Y], [2., 1., 1.], id="line"),
])
def test_affine_projection_preserves_unconstrained_coordinates(constraints, expected):
    linear, offset = affine_projector(constraints, np.ones(len(constraints)))
    point = np.array([2., 3., 5.])
    assert_allclose(point - (linear @ point - offset), expected, atol=1e-10)

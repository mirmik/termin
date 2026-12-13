"""Visibility-aware RGB filtering on a regular world-space probe grid."""

import numpy as np
import pytest

from termin.lighting import StaticVisibility
from termin.lighting.visibility_example import square


def empty_field():
    return StaticVisibility(np.empty((0, 3, 3), np.float32))


def wall(half):
    triangles = np.array(square(0, 0, 0, half), np.float32)
    return StaticVisibility(triangles[:, :, [2, 0, 1]].copy())


@pytest.mark.parametrize("shape", [(1, 1, 1), (6, 3, 11), (1, 17, 7)])
def test_constant_rgb_at_borders_and_obstacles(shape):
    rgb = np.empty((*shape, 3), np.float32)
    rgb[:] = [0.2, 0.3, 4]
    result = wall(8).filter_indirect(rgb, (-1.5, 0, 0), 1)
    assert result.dtype == np.float32 and result.flags.c_contiguous
    assert not np.shares_memory(rgb, result)
    np.testing.assert_array_equal(result, rgb)


def test_kernel_weights_and_noise_reduction():
    rgb = np.zeros((5, 5, 5, 3), np.float32)
    rgb[2, 2, 2] = [64, 32, 8]
    field = empty_field()
    result = field.filter_indirect(rgb, (0, 0, 0), 1)
    w = np.array([0, 1, 2, 1, 0])
    expected = np.einsum("i,j,k->ijk", w, w, w)
    np.testing.assert_array_equal(result, expected[..., None] * [1, 0.5, 0.125])
    noise = np.random.default_rng(42).random((10, 11, 12, 3), dtype=np.float32)
    filtered = field.filter_indirect(noise, (0, 0, 0), 0.5)
    assert filtered.std() < 0.4 * noise.std()
    np.testing.assert_array_equal(filtered, field.filter_indirect(noise, (0, 0, 0), 0.5))


def test_wall_stops_all_crossing_pairs():
    rgb = np.zeros((4, 3, 6, 3), np.float32)
    rgb[:, :, :3] = [2, 0.2, 1]
    # The wall lies between x indices 2 and 3. Include oblique paths in Z and Y.
    result = wall(10).filter_indirect(rgb, (-1.25, -0.5, -0.75), 0.5)
    np.testing.assert_array_equal(result, rgb)


def test_diagonal_cannot_cut_through_small_wall():
    rgb = np.zeros((1, 2, 2, 3), np.float32)
    rgb[0, 0, 0] = 3
    result = wall(0.25).filter_indirect(rgb, (-0.5, -0.5, 0), 1)
    assert np.all(result[0, 0, 1] > 0) and np.all(result[0, 1, 0] > 0)
    np.testing.assert_array_equal(result[0, 1, 1], [0, 0, 0])


def test_contacts_and_vertical_probe_bias():
    floor = StaticVisibility(np.array(square(0, 0, 0, 5), np.float32))
    rgb = np.zeros((2, 1, 1, 3), np.float32)
    rgb[1] = 3
    # Exactly on the floor, neither direction may use the other endpoint.
    np.testing.assert_array_equal(floor.filter_indirect(rgb, (0, 0, 0), 1, bias=0), rgb)
    np.testing.assert_array_equal(floor.filter_indirect(rgb, (0, 0, -1), 1, bias=0), rgb)
    # Lifting both probes puts them on the same side.
    result = floor.filter_indirect(rgb, (0, 0, 0), 1, bias=0.001)
    np.testing.assert_array_equal(result[:, 0, 0], [[1, 1, 1], [2, 2, 2]])


def test_sh_grid_preserves_signed_coefficients_and_shares_visibility():
    sh = np.zeros((1, 1, 2, 4, 3), np.float32)
    sample = np.array([[3, 6, 9], [-3, -6, -9], [0, 3, 0], [1.5, 0, -3]], np.float32)
    sh[0, 0, 0] = sample
    filtered = empty_field().filter_indirect(sh, (-0.5, 0, 0), 1)
    assert filtered.shape == sh.shape and filtered.dtype == np.float32 and filtered.flags.c_contiguous
    np.testing.assert_array_equal(filtered[0, 0, 0], sample * 2 / 3)
    np.testing.assert_array_equal(filtered[0, 0, 1], sample / 3)
    np.testing.assert_array_equal(wall(2).filter_indirect(sh, (-0.5, 0, 0), 1), sh)
    sh[0, 0, 0, 0, 2] = -1
    with pytest.raises(ValueError, match="RGB"):
        empty_field().filter_indirect(sh, (0, 0, 0), 1)
    sh[0, 0, 0, 0, 2] = 0
    sh[0, 0, 0, 2, 0] = np.inf
    with pytest.raises(ValueError, match="RGB"):
        empty_field().filter_indirect(sh, (0, 0, 0), 1)


@pytest.mark.parametrize("shape", [(2, 3, 3), (0, 1, 1, 3), (1, 1, 2, 4), (1, 1, 2, 3, 3), (1, 1, 2, 4, 2)])
def test_bad_grid_shape(shape):
    with pytest.raises(ValueError, match="rgb"):
        empty_field().filter_indirect(np.empty(shape, np.float32), (0, 0, 0), 1)


def test_bad_grid_values_and_coordinates():
    field = empty_field()
    rgb = np.zeros((2, 3, 4, 3), np.float32)
    for bad in (-1, np.inf, np.nan):
        rgb[0, 1, 2, 0] = bad
        with pytest.raises(ValueError, match="RGB"):
            field.filter_indirect(rgb, (0, 0, 0), 1)
    rgb.fill(0)
    with pytest.raises(ValueError, match="origin"):
        field.filter_indirect(rgb, (np.nan, 0, 0), 1)
    with pytest.raises(ValueError, match="precision"):
        field.filter_indirect(rgb, (1e20, 0, 0), 1)
    with pytest.raises(ValueError, match="spacing"):
        field.filter_indirect(rgb, (0, 0, 0), 0)
    with pytest.raises(ValueError, match="bias"):
        field.filter_indirect(rgb, (0, 0, 0), 1, bias=-0.1)
    with pytest.raises(TypeError):
        field.filter_indirect(rgb[:, :, ::2], (0, 0, 0), 1)

"""Transport checks for static lighting independent of any GPU or renderer."""

import numpy as np
import pytest

from termin.lighting import StaticVisibility
from termin.lighting.visibility_example import square

WHITE = (1, 1, 1)
BLACK = (0, 0, 0)
ORIGIN = np.zeros((1, 3), dtype=np.float32)


def cube(half):
    # Intentionally use both inward and outward winding.
    planes = np.array(square(0, 0, half, half) + square(0, 0, -half, half), np.float32)
    return np.concatenate([planes, np.roll(planes, 1, axis=2), np.roll(planes, 2, axis=2)])


def patches(triangles, resolution=1, base=WHITE, emission=BLACK):
    values = np.zeros((len(triangles), resolution, resolution, 12), dtype=np.float32)
    values[..., :3] = base
    values[..., 9:] = emission
    edge1 = triangles[:, 1] - triangles[:, 0]
    edge2 = triangles[:, 2] - triangles[:, 0]
    values[..., 4:7] = np.cross(edge1, edge2)[:, None, None, :]
    return values


def test_sky_miss_excluded_and_floor_reflects_only_upward():
    empty = StaticVisibility(np.empty((0, 3, 3), np.float32))
    np.testing.assert_array_equal(empty.indirect(ORIGIN, np.empty((0, 1, 1, 12), np.float32), WHITE), ORIGIN)
    triangles = np.array(square(0, 0, 0, 50), np.float32)
    surfaces = patches(triangles, base=(0.8, 0.2, 0.6))
    points = np.array([[0, 0, 0.0001], [0, 0, -0.0001]], np.float32)
    field = StaticVisibility(triangles)
    # Half of the sphere sees an almost infinite floor with an unobstructed sky.
    rgb = field.indirect(points, surfaces, (1, 2, 0.5))
    assert rgb.dtype == np.float32 and rgb.flags.c_contiguous
    np.testing.assert_allclose(rgb, [[0.4, 0.2, 0.15], BLACK])
    surfaces[..., 3] = 1  # Geometric visibility is already traced. No second AO factor.
    surfaces[..., 4:7] *= -1
    np.testing.assert_array_equal(field.indirect(points, surfaces, (1, 2, 0.5)), rgb)
    surfaces[..., 8] = 1
    np.testing.assert_array_equal(field.indirect(points, surfaces, WHITE), np.zeros_like(points))


@pytest.mark.parametrize("bounces", [1, 2, 3, 4])
def test_closed_room_matches_finite_diffuse_series(bounces):
    triangles = cube(2)
    base = np.array([0.25, 0.5, 1])
    emission = np.array([2, 0.5, 0.25])
    surfaces = patches(triangles, base=base, emission=emission)
    surfaces[..., 8] = 0.25
    # Every segment ends at another wall. Only the emission can supply energy.
    expected = emission * sum((base * 0.75) ** i for i in range(bounces + 1))
    rgb = StaticVisibility(triangles).indirect(ORIGIN, surfaces, (100, 100, 100), bounces=bounces, samples=512)
    np.testing.assert_allclose(rgb[0], expected)


def test_nearest_blocker_keeps_source_id_and_confines_normal_map():
    outside = cube(4)
    inside = cube(2)
    triangles = np.concatenate([outside, inside])
    surfaces = np.concatenate([patches(outside, emission=(0, 0, 20)), patches(inside)])
    surfaces[len(outside) :, ..., 4:7] = [1, 0.2, 0.3]
    order = np.random.default_rng(42).permutation(len(triangles))
    field = StaticVisibility(triangles[order])
    np.testing.assert_array_equal(field.indirect(ORIGIN, surfaces[order], WHITE, samples=1024, bounces=4), ORIGIN)
    surfaces[len(outside) :, ..., :3] = 0
    surfaces[len(outside) :, ..., 9:] = [0.5, 2, 0]
    np.testing.assert_array_equal(field.indirect(ORIGIN, surfaces[order], WHITE), [[0.5, 2, 0]])
    np.testing.assert_array_equal(field.indirect(ORIGIN, surfaces[order], WHITE, radius=1), ORIGIN)


def test_triangle_texture_barycentrics_and_bilinear_interpolation():
    triangles = np.array(square(0, 0, 0, 12), np.float32)
    surfaces = patches(triangles, resolution=4, base=BLACK)
    y, x = np.indices((4, 4))
    surfaces[0, ..., 9] = (x + 0.5) / 4
    surfaces[0, ..., 10] = (y + 0.5) / 4
    # At (3, -3) on triangle ABC, u=0.25, v=0.375. The downward
    # hemisphere sees that patch, the upward hemisphere sees no emitter.
    point = np.array([[3, -3, 0.00001]], np.float32)
    rgb = StaticVisibility(triangles).indirect(point, surfaces, BLACK, samples=64)
    np.testing.assert_allclose(rgb[0], [0.125, 0.1875, 0], atol=1e-5)


def test_deterministic_sampling_across_batches():
    triangles = cube(2)
    surfaces = patches(triangles, base=(0.1, 0.5, 0.9))
    surfaces[0:2, ..., 9:] = (1, 0.5, 0.25)
    field = StaticVisibility(triangles)
    points = np.random.default_rng(42).uniform(-1, 1, size=(1024, 3)).astype(np.float32)
    full = field.indirect(points, surfaces, BLACK, bounces=3)
    assert np.ptp(full[:, 0]) > 0
    parts = [field.indirect(chunk, surfaces, BLACK, bounces=3) for chunk in np.array_split(points, 7)]
    np.testing.assert_array_equal(np.concatenate(parts), full)
    assert field.indirect(points[:0], surfaces, WHITE).shape == (0, 3)


@pytest.mark.parametrize(
    "shape", [(2, 1, 12), (1, 1, 1, 12), (2, 1, 1, 11), (2, 2, 1, 12), (2, 0, 0, 12), (2, 33, 33, 12)]
)
def test_surface_shape_checked_before_trace(shape):
    field = StaticVisibility(np.array(square(0, 0, 0, 2), np.float32))
    with pytest.raises(ValueError, match="surfaces"):
        field.indirect(ORIGIN, np.zeros(shape, np.float32), BLACK)


@pytest.mark.parametrize(
    "field, value",
    [
        ("sky", (1, 0, np.inf)),
        ("sky", (-1, 1, 1)),
        ("samples", 0),
        ("bounces", 0),
        ("bounces", 5),
        ("radius", 0),
        ("bias", np.nan),
    ],
)
def test_bad_transport_settings(field, value):
    triangles = cube(1)
    kwargs = {"sky": WHITE, field: value}
    with pytest.raises(ValueError, match=field):
        StaticVisibility(triangles).indirect(ORIGIN, patches(triangles), **kwargs)


def test_bad_surface_values():
    triangles = cube(1)
    surfaces = patches(triangles)
    surfaces[3, 0, 0, 9] = np.nan
    with pytest.raises(ValueError, match="triangle 3"):
        StaticVisibility(triangles).indirect(ORIGIN, surfaces, WHITE)

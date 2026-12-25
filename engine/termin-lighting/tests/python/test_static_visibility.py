"""Offline visibility uses the installed binding and no graphics context."""

import numpy as np
import pytest

from termin.lighting import StaticVisibility
from termin.lighting.visibility_example import square


def canopy():
    return np.array(square(0, 0, 0, 20) + square(0, 0, 1, 1.5), dtype=np.float32)


def upward(points):
    normals = np.zeros_like(points)
    normals[:, 2] = 2
    return normals


def test_plane_canopy_and_moving_light():
    triangles = canopy()
    field = StaticVisibility(triangles)
    triangles.fill(np.nan)  # The tree owns its inputs.
    points = np.array([[-2, 0, 0], [0, 0, 0], [2, 0, 0]], dtype=np.float32)
    normals = upward(points)
    sky = field.hemisphere(points, normals, samples=128, radius=8)
    assert sky.dtype == np.float32 and sky.flags.c_contiguous
    assert sky[1] < 0.4 and min(sky[0], sky[2]) > 0.6
    np.testing.assert_array_equal(field.hemisphere(points, normals, radius=0.5), np.ones(3))
    np.testing.assert_array_equal(field.directional(points, normals, (1, 0, 1)), [0, 0, 1])
    np.testing.assert_array_equal(field.directional(points, normals, (-3, 0, 3)), [1, 0, 0])
    np.testing.assert_array_equal(field.directional(points, normals, (0, 0, 1), radius=0.5), np.ones(3))


def test_bvh_grid_and_arbitrary_batches_match():
    triangles = square(0, 0, 0, 25)
    for x in range(-10, 11, 5):
        triangles.extend(square(x, 0, 1, 1))
    field = StaticVisibility(np.array(triangles, dtype=np.float32))
    y, x = np.mgrid[-2:2:42j, -13:13:113j]
    points = np.stack([x, y, np.zeros_like(x)], axis=2).reshape(-1, 3).astype(np.float32)
    normals = upward(points)
    sky = field.hemisphere(points, normals, samples=31)
    np.testing.assert_array_equal(sky, field.hemisphere(points, normals, samples=31))
    chunks = [field.hemisphere(chunk, upward(chunk), samples=31) for chunk in np.array_split(points, 21)]
    np.testing.assert_array_equal(sky, np.concatenate(chunks))
    selection = [2947, 85, 11, 2196, 11]
    np.testing.assert_array_equal(sky[selection], field.hemisphere(points[selection], normals[selection], samples=31))
    blocked = np.zeros_like(y, dtype=bool)
    for center in range(-10, 11, 5):
        blocked |= (np.abs(points[:, 0].reshape(x.shape) - center) <= 1) & (np.abs(y) <= 1)
    np.testing.assert_array_equal(field.directional(points, normals, [0, 0, 1]), ~blocked.ravel())


def test_normal_bias_orientation_and_two_sided_geometry():
    wall = np.array(square(0, 0, 0, 20), dtype=np.float32)[:, :, [2, 0, 1]].copy()
    field = StaticVisibility(wall)
    points = np.array([[-0.001, 0, 0], [0.001, 2, 3], [0, 0, 0]], dtype=np.float32)
    normals = np.array([[1, 0, 0], [-4, 0, 0], [2, 0, 0]], dtype=np.float32)
    np.testing.assert_array_equal(field.hemisphere(points, normals, bias=0.0001), [0, 0, 1])
    np.testing.assert_array_equal(field.hemisphere(points, normals, bias=0.002), [1, 1, 1])
    # No normal cosine is applied to a clear parallel ray.
    np.testing.assert_array_equal(field.directional(points, normals, [0, 1, 0]), np.ones(3))


def test_empty_batch_clear_scene_and_degenerate_face():
    for n in (0, 1):
        field = StaticVisibility(np.zeros((n, 3, 3), dtype=np.float32))
        points = np.zeros((n, 3), dtype=np.float32)
        normals = upward(points)
        np.testing.assert_array_equal(field.hemisphere(points, normals), np.ones(n))
        np.testing.assert_array_equal(field.directional(points, normals, [0, 0, 1]), np.ones(n))


def test_coincident_centroids_and_isolated_faces():
    # A bin split is impossible within each pile. Also exercise the end bins
    # of a much larger parent and the parallel-slab ray path.
    faces = np.array(square(0, 0, 1, 1), np.float32)
    pile = np.repeat(faces[:1], 257, axis=0)
    triangles = np.concatenate([pile, pile + [5000, 0, 0], pile - [2, 0, 0]]).astype(np.float32)
    points = np.array([[-2, -0.5, 0], [0, -0.5, 0], [10, -0.5, 0], [5000, -0.5, 0]], np.float32)
    field = StaticVisibility(triangles)
    for direction in ((0, 0, 1), (0.25, 0.1, 1)):
        np.testing.assert_array_equal(field.directional(points, upward(points), direction), [0, 0, 1, 0])


def test_probe_bsp_merges_repeated_subtrees_across_batches():
    # Each active cell is cut twice. The same three masks occur on both
    # sides of a batch boundary and repeated walls share their node records.
    faces = square(0, 0, 0.25, 200) + square(0, 0, 0.75, 200)
    field = StaticVisibility(np.array(faces, np.float32))
    shape = (71, 65, 2)
    data = field.probe_bsp(shape, (0, 0, 0), 1)
    assert data == field.probe_bsp(shape, (0, 0, 0), 1)
    count = int(np.prod(shape))
    roots = np.frombuffer(data, dtype="<u4", count=count).reshape(shape[::-1])
    assert np.all(roots[1] == 255) and np.all(roots[:, -1] == 255) and np.all(roots[:, :, -1] == 255)
    nodes = np.frombuffer(data, dtype="<u4", offset=count * 4).reshape(-1, 6)
    assert len(nodes) == 2
    np.testing.assert_array_equal(nodes[:, 4:], [[0, 0xf0], [0x0f, 256]])
    assert np.all(roots[0, :-1, :-1] == 257)


@pytest.mark.parametrize("shape", [(3, 3), (3, 3, 2), (4, 2, 3), (2, 3, 3, 1)])
def test_bad_triangle_shape(shape):
    with pytest.raises(ValueError, match="triangles"):
        StaticVisibility(np.zeros(shape, dtype=np.float32))


def test_bad_arrays():
    triangles = canopy()
    with pytest.raises(TypeError):
        StaticVisibility(triangles.astype(np.float64))
    with pytest.raises(TypeError):
        StaticVisibility(triangles[::2])
    field = StaticVisibility(triangles)
    triangles[2, 0, 1] = np.inf
    with pytest.raises(ValueError, match="triangle 2"):
        StaticVisibility(triangles)
    points = np.zeros((2, 3), dtype=np.float32)
    normals = upward(points)
    with pytest.raises(ValueError, match="points"):
        field.hemisphere(points.reshape(3, 2), normals)
    with pytest.raises(ValueError, match="normals"):
        field.directional(points, normals[:1], (0, 0, 1))
    with pytest.raises(ValueError, match="normal at row 1"):
        field.hemisphere(points, np.array([[0, 0, 1], [0, 0, 0]], np.float32))
    with pytest.raises(ValueError, match="normal at row 0"):
        field.hemisphere(points, normals * np.nan)
    points[1, 0] = np.nan
    with pytest.raises(ValueError, match="point at row 1"):
        field.directional(points, normals, (0, 0, 1))


@pytest.mark.parametrize(
    "keyword, value",
    [
        ("samples", 0),
        ("samples", 65537),
        ("bias", -1.0),
        ("bias", np.nan),
        ("radius", 0),
        ("radius", np.inf),
        ("direction", (0, 0, 0)),
        ("direction", (np.nan, 0, 1)),
    ],
)
def test_bad_settings(keyword, value):
    field = StaticVisibility(canopy())
    method = field.directional if keyword == "direction" else field.hemisphere
    points = np.zeros((1, 3), dtype=np.float32)
    with pytest.raises(ValueError, match=keyword):
        method(points, upward(points), **{keyword: value})

"""Lightmap coordinates, bilinear footprints and static lighting without a GPU."""

import math

import numpy as np
import pytest

from termin.geombase import Vec3
from termin.lighting import Light, StaticVisibility, lightmap_layout, trace_lightmap


def quad():
    a, b, c, d = (0, 0, 0), (2, 0, 0), (2, 1, 0), (0, 1, 0)
    return np.array([[a, b, c], [c, d, a]], np.float32)


def surfaces(triangles):
    table = np.zeros((len(triangles), 1, 1, 12), np.float32)
    table[..., 6] = 1
    return table


def test_coplanar_charts_preserve_density_and_respect_sections_and_gutters():
    vertices = quad()
    before = vertices.copy()
    w, h, charts, uv = lightmap_layout(vertices, [2], 8)
    assert (w, h, charts) == (18, 10, 1)
    np.testing.assert_array_equal(vertices, before)
    np.testing.assert_array_equal(uv[0, [0, 2]], uv[1, [2, 0]])
    np.testing.assert_allclose(uv[0] * [w, h], [[1, 1], [17, 1], [17, 9]])
    # Same triangles in two sections have independent charts, even when
    # their materials happen to match. No hardware bilinear tap can overlap.
    w, h, charts, uv = lightmap_layout(vertices, [1, 1], 8)
    assert charts == 2
    taps = uv * [w, h] - 0.5
    lo = np.floor(taps.min(axis=1))
    hi = np.ceil(taps.max(axis=1))
    assert np.all(lo >= 0) and np.all(hi < [w, h])
    assert np.any(hi[0] < lo[1]) or np.any(hi[1] < lo[0])
    np.testing.assert_array_equal(lightmap_layout(vertices, [1, 1], 8)[3], uv)


def test_rotated_and_folded_sections_and_collapsed_poles():
    triangles = quad() @ np.array([[0, -1, 0], [0, 0, 1], [1, 0, 0]], dtype=np.float32)
    assert lightmap_layout(triangles, [2], 4)[:3] == (10, 6, 1)
    triangles[1, 1, 0] += 1
    triangles = np.concatenate([triangles, np.zeros((1, 3, 3), np.float32)])
    _, _, charts, uv = lightmap_layout(triangles, [3], 8)
    assert charts == 2
    np.testing.assert_array_equal(uv[2], 0)
    with pytest.raises(ValueError, match="non-degenerate"):
        lightmap_layout(triangles[2:], [1], 1)


def test_different_instances_of_one_mesh_and_border_replication():
    vertices = quad()
    triangles = np.concatenate([vertices, vertices + (4, 0, 0), vertices + (0, 0, 1)]).astype(np.float32)
    w, h, count, uv = lightmap_layout(triangles, [2, 2, 2], 4)
    assert count == 3
    visibility = StaticVisibility(triangles)
    lamp = Light(direction=Vec3(0, 0, -1), color=Vec3(1, 0.125, 0), intensity=math.pi)
    pixels, used = trace_lightmap(visibility, triangles, uv, (w, h), surfaces(triangles), (0, 0, 0), baked=[lamp])
    assert used == 3 * 8 * 4
    assert pixels.shape == (h, w, 4)
    for i, expected in enumerate([[0, 0, 0], [1, 0.125, 0], [1, 0.125, 0]]):
        footprint = uv[2 * i:2 * i + 2].reshape(-1, 2) * [w, h] - 0.5
        x0, y0 = np.floor(footprint.min(axis=0)).astype(int)
        x1, y1 = np.ceil(footprint.max(axis=0)).astype(int)
        patch = pixels[y0:y1 + 1, x0:x1 + 1, 1:]
        np.testing.assert_allclose(patch, np.broadcast_to(expected, patch.shape))


def test_texels_receive_direct_sky_and_use_surface_normals():
    triangles = quad()
    visibility = StaticVisibility(triangles)
    w, h, _, uv = lightmap_layout(triangles, [2], 2)
    material = surfaces(triangles)
    sky = (0.25, 0.5, 1)
    pixels, _ = trace_lightmap(visibility, triangles, uv, (w, h), material, sky)
    np.testing.assert_allclose(pixels, np.broadcast_to([1, *sky], pixels.shape))
    material[..., 6] = -1
    pixels, _ = trace_lightmap(visibility, triangles, uv, (w, h), material, sky)
    np.testing.assert_array_equal(pixels, 0)


def test_invalid_layout_and_raster_inputs():
    triangles = quad()
    for sections in ([3], [1], [], [0, 2]):
        with pytest.raises(ValueError, match="section"):
            lightmap_layout(triangles, sections, 1)
    for density in [float("inf"), -1, 0, 8192]:
        with pytest.raises(ValueError, match="lightmap-density"):
            lightmap_layout(triangles, [2], density)
    w, h, _, uv = lightmap_layout(triangles, [2], 1)
    field = StaticVisibility(triangles)

    def trace(coords, size=(w, h)):
        return trace_lightmap(field, triangles, coords, size, surfaces(triangles), (0, 0, 0))

    with pytest.raises(ValueError, match="dimensions"):
        trace(uv, (4097, 1))
    with pytest.raises(ValueError, match="UV"):
        trace(uv[:1])
    uv[0, 0, 0] = np.nan
    with pytest.raises(ValueError, match="UV"):
        trace(uv)

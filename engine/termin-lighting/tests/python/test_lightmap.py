"""Lightmap coordinates, bilinear footprints and static lighting without a GPU."""

import math
from itertools import pairwise

import numpy as np
import pytest

from termin.geombase import Vec3
from termin.lighting import Light, LightType, StaticVisibility, lightmap_layout, trace_lightmap
from termin.lighting.visibility_example import square


def quad():
    a, b, c, d = (0, 0, 0), (2, 0, 0), (2, 1, 0), (0, 1, 0)
    return np.array([[a, b, c], [c, d, a]], np.float32)


def surfaces(triangles):
    table = np.zeros((len(triangles), 1, 1, 12), np.float32)
    table[..., 6] = 1
    return table


def box(center, size):
    sides = np.array(square(0, 0, 0.5, 0.5) + square(0, 0, -0.5, 0.5))
    return np.concatenate([np.roll(sides, axis, axis=2) for axis in range(3)]) * size + center


def floor_with(blocker, *, floor=None, density=4, sky=(1, 1, 1), **options):
    # Keep the blockers in the BVH but only assign chart coordinates to the floor.
    floor = quad() if floor is None else floor
    w, h, _, coords = lightmap_layout(floor, [2], density)
    triangles = np.concatenate([floor, blocker]).astype(np.float32)
    pixels, count, sampling = trace_lightmap(StaticVisibility(triangles), triangles, coords, (w, h),
                                             surfaces(triangles), sky, return_diagnostics=True,
                                             occluder_triangles=len(blocker), **options)
    assert count == (w - 2) * (h - 2)
    return pixels[1:-1, 1:-1], sampling


@pytest.mark.parametrize("samples", [32, 256])
def test_thin_trim_does_not_blacken_a_whole_texel(samples):
    # ColdRelayFrost. The biased centre (0.875, y, 0.001) is inside the first trim.
    columns = []
    for x in (0.88, 0.90):
        trim = box((x, 0.5, 0.004), (0.021, 1, 0.009))
        pixels, stats = floor_with(trim, samples=samples)
        repeat, repeated_stats = floor_with(trim, samples=samples)
        np.testing.assert_array_equal(pixels, repeat)
        assert repeated_stats == stats
        assert stats["positions_per_texel"] == 4 and stats["center_only_texels"] == 0
        if x == 0.88:
            assert stats["recovered_texels"] == 4 and stats["guarded_texels"] == 0
            assert [item["triangle"] for item in stats["recoveries"]] == [0, 1]
            assert sum(item["texels"] for item in stats["recoveries"]) == 4
            for item in stats["recoveries"]:
                assert item["pixel"][0] == 4
                assert item["position"][0] == pytest.approx(0.875, abs=2e-5)
        else:
            assert stats["guarded_texels"] == 4 and stats["recovered_texels"] == 0
            assert not stats["recoveries"]
        columns.append(pixels[:, 3])
    assert np.min(columns) > 0.85
    np.testing.assert_allclose(*columns, atol=0.1)


def test_subtexel_origins_do_not_cross_walls_or_brighten_enclosed_texels():
    lamp = Light(type=LightType.POINT, position=Vec3(1.5, 0.5, 0.75), intensity=math.pi)
    # The wall crosses the footprint of column 3, whose centre is on the unlit side.
    # A thin wall can have open sample positions on *both* sides.
    for x in (0.91, 0.875):
        wall = box((x, 0.5, 0.5), (0.021, 2, 1.1))
        pixels, stats = floor_with(wall, sky=(0, 0, 0), baked=[lamp], samples=256)
        assert stats["recovered_texels"] == 0
        np.testing.assert_array_equal(pixels[:, :4, 1:], 0)
        assert np.min(pixels[:, 4:, 1:]) > 0
    covered = box((0.875, 0.5, 0.004), (0.4, 2, 0.009))
    pixels, _ = floor_with(covered, baked=[lamp])
    np.testing.assert_array_equal(pixels[:, 3], 0)


def test_recovery_next_to_wall_stays_on_dark_side():
    trim = box((0.88, 0.5, 0.004), (0.021, 1, 0.009))
    wall = box((0.94, 0.5, 0.5), (0.021, 2, 1.1))
    lamp = Light(type=LightType.POINT, position=Vec3(1.5, 0.5, 0.75), intensity=math.pi)
    pixels, stats = floor_with(np.concatenate([trim, wall]), sky=(0, 0, 0), baked=[lamp])
    assert stats["recovered_texels"] == 4
    np.testing.assert_array_equal(pixels[:, :4, 1:], 0)
    assert np.min(pixels[:, 4:, 1:]) > 0


def test_baked_shadow_samples_cross_the_quad_diagonal_but_not_the_chart_border():
    # A triangular ceiling casts a diagonal shadow exactly on the shared edge.
    ceiling = quad()[:1] + (0, 0, 1)
    lamp = Light(direction=Vec3(0, 0, -1), intensity=math.pi)
    vertices = quad()
    vertices[:, :, 0] *= 0.5
    ceiling[:, :, 0] *= 0.5
    pixels, _ = floor_with(ceiling, floor=vertices, sky=(0, 0, 0), baked=[lamp], samples=256)
    red = pixels[:, :, 1]
    np.testing.assert_allclose(red.diagonal(), 0.5)
    np.testing.assert_array_equal(red[np.triu_indices(4, 1)], 0)
    np.testing.assert_array_equal(red[np.tril_indices(4, -1)], 1)


def test_point_shadow_and_path_budget_across_raster_strips():
    # A point above the shared diagonal projects that diagonal onto itself.
    # Put a strip boundary through the quad and choose an odd path budget.
    floor = quad()
    floor[:, :, 0] *= 0.5
    lamp = Light(type=LightType.POINT, position=Vec3(0.5, 0.5, 2), intensity=math.pi)
    ceiling = floor[:1] + (0, 0, 1)
    pixels, stats = floor_with(ceiling, floor=floor, density=70, samples=31, sky=(0, 0, 0), baked=[lamp])
    assert stats["recovered_texels"] == stats["guarded_texels"] == stats["center_only_texels"] == 0
    red = pixels[..., 1]
    np.testing.assert_array_equal(red[np.triu_indices(70, 1)], 0)
    assert np.min(red[np.tril_indices(70, -1)]) > 0.94
    np.testing.assert_allclose(red.diagonal(), 0.5, atol=0.03)
    np.testing.assert_allclose(pixels[..., 0] * 31, np.rint(pixels[..., 0] * 31), atol=1e-5)


def test_lightmap_receiver_scales_preserve_world_texel_size_and_section_isolation():
    faces = np.tile(quad(), (2, 1, 1))
    w, h, charts, uv = lightmap_layout(faces, [2, 2], 8, section_scales=[0.5, 2])
    assert charts == 2
    span = np.ptp((uv * [w, h]).reshape(2, 6, 2), axis=1)
    np.testing.assert_allclose(span, [[8, 4], [32, 16]], atol=1e-5)
    for bad in ([2], [1, 2, 3], [0, 1], [-1, 1], [1, np.inf], [np.nan, 1]):
        with pytest.raises(ValueError, match="(scale|density)"):
            lightmap_layout(faces, [2, 2], 8, section_scales=bad)
    visibility = StaticVisibility(faces)
    for missing in (1, 3, 4, 5):
        with pytest.raises(ValueError, match="UV"):
            trace_lightmap(visibility, faces, uv[:2], (w, h), surfaces(faces), (1, 1, 1),
                           occluder_triangles=missing)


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


def test_gently_curved_grid_shares_uv_edges_without_rewriting_source_positions():
    # A small height field with a different normal on every triangle.
    y, x = np.mgrid[0:5, 0:5]
    points = np.stack((x, y, 0.02 * (x * y + x * x)), axis=-1).astype(np.float32) / 8
    a, b = points[:-1, :-1], points[:-1, 1:]
    c, d = points[1:, 1:], points[1:, :-1]
    grid = np.stack((a, b, c, c, d, a), axis=2).reshape(-1, 3, 3)
    original = grid.copy()
    w, h, charts, uv = lightmap_layout(grid, [len(grid)], 8)
    assert charts == 1
    assert w * h < len(grid) * 2
    np.testing.assert_array_equal(grid, original)
    np.testing.assert_array_equal(uv, lightmap_layout(grid, [len(grid)], 8)[3])
    by_vertex = {}
    for point, texcoord in zip(grid.reshape(-1, 3), uv.reshape(-1, 2), strict=True):
        assert by_vertex.setdefault(tuple(point), tuple(texcoord)) == tuple(texcoord)


@pytest.mark.parametrize("steps", [8, 9])
def test_gently_rising_spiral_cannot_share_filter_taps_across_turns(steps):
    # One turn touches the first edge in projection. The next step overlaps
    # the whole first quad. All normals stay within 10 degrees of vertical.
    ring = []
    for i in range(steps + 1):
        angle = (i % 8) * math.pi / 4
        ring.append([(r * math.cos(angle), r * math.sin(angle), 0.08 * max(0, i - 1)) for r in (1, 2)])
    faces = []
    for (a, b), (d, c) in pairwise(ring):
        faces.extend([[a, b, c], [c, d, a]])
    triangles = np.array(faces, np.float32)
    w, h, charts, uv = lightmap_layout(triangles, [len(faces)], 8)
    assert charts == 2
    taps = uv * [w, h] - 0.5
    first, last = taps[:2].reshape(-1, 2), taps[-2:].reshape(-1, 2)
    assert (np.any(np.ceil(first.max(axis=0)) < np.floor(last.min(axis=0)))
            or np.any(np.ceil(last.max(axis=0)) < np.floor(first.min(axis=0))))


def test_flat_strip_keeps_one_chart_even_above_curved_patch_limit():
    strip = np.concatenate([quad() + (2 * x, 0, 0) for x in range(40)]).astype(np.float32)
    assert lightmap_layout(strip, [len(strip)], 4)[:3] == (322, 6, 1)
    assert lightmap_layout(strip, [len(strip)], 40)[:3] == (3202, 42, 1)


def test_disconnected_curved_receivers_in_one_section_keep_separate_lighting():
    lower = quad()
    lower[1, 1, 2] = 0.1
    # Same footprint, less than one texel apart in height. Only the upper
    # patch sees the directional lamp, even at the edge of its bilinear gutter.
    triangles = np.concatenate([lower, lower + np.float32([0, 0, 0.05])])
    w, h, charts, uv = lightmap_layout(triangles, [4], 4)
    assert charts == 2
    lamp = Light(direction=Vec3(0, 0, -1), intensity=math.pi)
    pixels, _ = trace_lightmap(StaticVisibility(triangles), triangles, uv, (w, h),
                               surfaces(triangles), (0, 0, 0), baked=[lamp], section_counts=[4])
    for pair, expected in [(uv[:2], 0), (uv[2:], 1)]:
        taps = pair.reshape(-1, 2) * [w, h] - 0.5
        x0, y0 = np.floor(taps.min(axis=0)).astype(int)
        x1, y1 = np.ceil(taps.max(axis=0)).astype(int)
        np.testing.assert_allclose(pixels[y0:y1 + 1, x0:x1 + 1, 1:], expected, atol=1e-6)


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


def split_floor(*, wall=None, wall_end=1.5, rise=0, hard=False, extra_face=False, sections=None):
    # Reuse a layout with separate islands, even when the floor is one section.
    right = quad() + (2, 0, 0)
    right[..., 2] = rise * (right[..., 0] - 2)
    floor = np.concatenate([quad(), right]).astype(np.float32)
    w, h, _, coords = lightmap_layout(floor, [2, 2], 4)
    triangles = floor
    if wall is not None:
        blocker = box((wall, wall_end - 1, 0.5), (0.021, 2, 1.1))
        triangles = np.concatenate([floor, blocker]).astype(np.float32)
    if extra_face:
        triangles = np.concatenate([floor, floor[:1]])
    uv = np.zeros((len(triangles), 3, 2), np.float32)
    uv[:4] = coords
    lamp = Light(type=LightType.POINT, position=Vec3(2.5, 0.5, 0.7), intensity=math.pi)
    materials = surfaces(triangles)
    if hard:
        materials[2:4, :, :, 4:7] = np.array([-rise, 0, 1]) / math.hypot(rise, 1)
    pixels, _, stats = trace_lightmap(
        StaticVisibility(triangles), triangles, uv, (w, h), materials, (0, 0, 0),
        baked=[lamp], section_counts=[len(triangles)] if sections is None else sections,
        return_diagnostics=True)
    return pixels, coords, stats["seam_samples"]


def edge_samples(pixels, coords):
    # Walk the same world edge from y=0 to y=1 on both charts.
    result = []
    for a, b in ((coords[0, 1], coords[0, 2]), (coords[3, 2], coords[3, 1])):
        for t in (0.25, 0.5, 0.75):
            p = ((1 - t) * a + t * b) * [pixels.shape[1], pixels.shape[0]] - 0.5
            x, y = np.floor(p).astype(int)
            u, v = p - [x, y]
            result.append([1 - v, v] @ pixels[y:y + 2, x:x + 2, 1] @ [1 - u, u])
    return np.array(result).reshape(2, 3)


def test_stitch_matches_bilinear_samples_only_within_a_section():
    raw, uv, count = split_floor(sections=[])
    separate, _, separate_count = split_floor(sections=[2, 2])
    assert count == separate_count == 0
    np.testing.assert_array_equal(raw, separate)
    stitched, _, accepted = split_floor()
    assert accepted > 0
    np.testing.assert_array_equal(stitched, split_floor()[0])
    before, after = edge_samples(raw, uv), edge_samples(stitched, uv)
    assert np.min(np.abs(before[0] - before[1])) > 0.1
    np.testing.assert_allclose(after[0], after[1], atol=0.02)
    assert np.count_nonzero(stitched[..., 1] != raw[..., 1]) <= 4 * 6
    assert np.all((stitched[..., 0] >= 0) & (stitched[..., 0] <= 1))


@pytest.mark.parametrize("wall", [2, 2.03])
def test_stitch_keeps_dark_side_of_thin_wall_in_same_section(wall):
    raw, _, _ = split_floor(wall=wall, sections=[])
    pixels, uv, count = split_floor(wall=wall)
    assert count == 0
    np.testing.assert_array_equal(pixels, raw)
    dark, lit = edge_samples(pixels, uv)
    np.testing.assert_array_equal(dark, 0)
    assert np.min(lit) > 0


def test_stitch_limits_correction_where_a_wall_ends_halfway_along_the_seam():
    raw, uv, _ = split_floor(wall=2, wall_end=0.5, sections=[])
    pixels, _, accepted = split_floor(wall=2, wall_end=0.5)
    assert 0 < accepted < split_floor()[2]
    before, after = edge_samples(raw, uv), edge_samples(pixels, uv)
    # At y=0.25 the dark and lit sides share filter taps with the open
    # half of the edge. Neither side should follow its opposite here.
    assert before[0, 0] == 0 and before[1, 0] > 0.8
    np.testing.assert_allclose(after[:, 0], before[:, 0], atol=0.01)
    # At y=0.75 the two samples must still converge.
    assert abs(before[0, 2] - before[1, 2]) > 0.1
    assert abs(after[0, 2] - after[1, 2]) < 0.02


def test_stitch_skips_creases_and_nonmanifold_edges_and_validates_sections():
    # Same 23-degree bend with interpolated normals vs a hard edge.
    assert split_floor(rise=0.43)[2] > 0
    assert split_floor(rise=0.43, hard=True)[2] == 0
    assert split_floor(rise=0.5)[2] == 0
    assert split_floor(extra_face=True)[2] == 0
    for counts in ([3], [0, 4], [2, 3]):
        with pytest.raises(ValueError, match="section"):
            split_floor(sections=counts)

"""Delaunay constraints and invariants of polygon triangulation and refinement."""

from collections import Counter
from itertools import combinations

import numpy as np
import pytest

from termin.navmesh.triangulation import (
    delaunay_flip,
    ear_clipping,
    ear_clipping_refined,
    extract_boundary_edges,
    in_circumcircle,
    refine_triangulation,
)


def _area(polygon):
    x, y = polygon.T
    return abs(x @ np.roll(y, -1) - y @ np.roll(x, -1)) / 2


def _checked_edges(vertices, triangles, expected_area):
    triangles = np.asarray(triangles)
    assert triangles.shape == (len(triangles), 3)
    assert triangles.min() >= 0 and triangles.max() < len(vertices)

    area = 0.0
    edges = Counter()
    for triangle in triangles:
        face_area = _area(vertices[triangle])
        assert face_area > 1e-6, f"Degenerate triangle {triangle}"
        area += face_area
        edges.update(combinations(sorted(triangle), 2))
    assert area == pytest.approx(expected_area, abs=1e-5)
    assert max(edges.values()) <= 2, edges.most_common(1)
    return edges


def test_circumcircle_excludes_its_boundary():
    triangle = (0, 0, 2, 0, 1, 2)
    assert in_circumcircle(*triangle, 1, 0.5)
    assert not in_circumcircle(*triangle, 1, -0.5)
    assert not in_circumcircle(*triangle, 1, 5)


def test_delaunay_only_flips_the_unconstrained_diagonal():
    # Vertex 2 is inside the circumcircle of (0, 1, 3), so (0, 2) is preferred.
    vertices = np.array([(0, 0), (4, 0), (3, 1), (0, 3)], dtype=np.float32)
    triangles = [(0, 1, 3), (1, 2, 3)]
    area = _area(vertices)
    boundary = extract_boundary_edges(4)
    assert boundary == {(0, 1), (1, 2), (2, 3), (0, 3)}

    constrained = delaunay_flip(vertices, triangles, boundary | {(1, 3)})
    assert _checked_edges(vertices, constrained, area)[1, 3] == 2

    flipped = delaunay_flip(vertices, triangles, boundary)
    assert _checked_edges(vertices, flipped, area)[0, 2] == 2
    optimized = ear_clipping(vertices, optimize=True)
    assert _checked_edges(vertices, optimized, area)[0, 2] == 2


_ANGLES = np.arange(5) * (2 * np.pi / 5)
_L_SHAPE = [(0, 0), (6, 0), (6, 3), (3, 3), (3, 6), (0, 6)]


@pytest.mark.parametrize("points", [
    pytest.param([(0, 0), (1, 0), (1, 1), (0, 1)], id="square"),
    pytest.param(np.column_stack([np.cos(_ANGLES), np.sin(_ANGLES)]), id="pentagon"),
    pytest.param(_L_SHAPE, id="concave"),
])
def test_ear_clipping_preserves_polygon_boundary_and_area(points):
    vertices = np.array(points, dtype=np.float32)
    boundary = extract_boundary_edges(len(vertices))
    for optimize in (False, True):
        triangles = ear_clipping(vertices, optimize=optimize)
        assert len(triangles) == len(vertices) - 2
        edges = _checked_edges(vertices, triangles, _area(vertices))
        assert {edge for edge, count in edges.items() if count == 1} == boundary, optimize


def test_single_small_triangle_needs_no_flips_or_splits():
    vertices = np.array([(0, 0), (1, 0), (0.5, 0.5)], dtype=np.float32)
    triangles = [(0, 1, 2)]
    assert delaunay_flip(vertices, triangles) == triangles
    refined, faces = refine_triangulation(vertices, triangles, max_edge_length=2)
    np.testing.assert_array_equal(refined, vertices)
    assert faces == triangles


def _assert_refinement(polygon, vertices, triangles, limit):
    np.testing.assert_allclose(vertices[:len(polygon)], polygon)
    edges = _checked_edges(vertices, triangles, _area(polygon))
    assert len(vertices) > len(polygon)
    assert len(triangles) > len(polygon) - 2
    for a, b in edges:
        length = np.linalg.norm(vertices[a] - vertices[b])
        assert length <= limit + 1e-5, f"Edge {(a, b)} has length {length}"


@pytest.mark.parametrize(("points", "faces", "limit"), [
    pytest.param([(0, 0), (10, 0), (5, 5)], [(0, 1, 2)], 5, id="single-triangle"),
    pytest.param(
        [(0, 0), (10, 0), (10, 1), (0, 1)],
        [(0, 1, 2), (0, 2, 3)], 2, id="shared-diagonal",
    ),
])
def test_refinement_splits_long_edges(points, faces, limit):
    polygon = np.array(points, dtype=np.float32)
    vertices, triangles = refine_triangulation(polygon, faces, max_edge_length=limit)
    _assert_refinement(polygon, vertices, triangles, limit)


@pytest.mark.parametrize(("points", "limit"), [
    pytest.param([(0, 0), (10, 0), (10, 10), (0, 10)], 3, id="square"),
    pytest.param(_L_SHAPE, 2, id="concave"),
])
def test_refined_ear_clipping_respects_the_edge_limit(points, limit):
    polygon = np.array(points, dtype=np.float32)
    vertices, triangles = ear_clipping_refined(polygon, max_edge_length=limit)
    _assert_refinement(polygon, vertices, triangles, limit)

"""Portal orientation, direct visibility and shortest paths through flat corridors."""

from itertools import pairwise

import numpy as np
import pytest

from termin.navmesh.pathfinding import (
    RegionGraph,
    astar_triangles,
    funnel_algorithm,
    get_portals_from_path,
    navmesh_line_of_sight,
)


def _xz(x, z):
    return np.array([x, 0, z], dtype=np.float32)


def test_funnel_without_portals_keeps_both_endpoints():
    start, end = _xz(0, 0), _xz(5, 5)
    np.testing.assert_array_equal(funnel_algorithm(start, end, []), [start, end])


def test_funnel_turns_at_the_limiting_endpoint_of_each_portal():
    start, end = _xz(0, 0), _xz(5, -5)
    portals = [(_xz(3, -1), _xz(3, 1)), (_xz(4, -2), _xz(6, -2))]
    np.testing.assert_array_equal(funnel_algorithm(start, end, portals), [
        start, _xz(3, -1), _xz(4, -2), end,
    ])


def test_touching_portals_allow_a_straight_path_along_their_boundaries():
    # A collinear waypoint on a portal is allowed, but a detour is not.
    portals = [
        (_xz(2, 0), _xz(2, 1)), (_xz(4, -1), _xz(4, 0)),
        (_xz(6, 0), _xz(6, 1)), (_xz(8, -1), _xz(8, 0)),
    ]
    start, end = _xz(0, 0), _xz(10, 0)
    path = np.array(funnel_algorithm(start, end, portals))
    np.testing.assert_array_equal(path[[0, -1]], [start, end])
    assert np.all(path[:, 1:] == 0)
    assert np.all(np.diff(path[:, 0]) >= 0)


def test_visibility_and_astar_cannot_jump_between_islands():
    vertices = np.array([
        _xz(0, 0), _xz(2, 0), _xz(1, 2), _xz(1, -2),
        _xz(5, 0), _xz(7, 0), _xz(6, 2),
    ])
    triangles = np.array([(0, 1, 2), (0, 3, 1), (4, 5, 6)], dtype=np.int32)
    region = RegionGraph.from_mesh(vertices, triangles)

    def visible(end):
        return navmesh_line_of_sight(_xz(1, 1), end, 0, triangles, vertices, region.neighbors)

    assert visible(_xz(1, 0.5))
    assert visible(_xz(1, -1))
    assert not visible(_xz(6, 1))
    assert astar_triangles(0, 2, region.neighbors, region.centroids) is None


def _strip(*cross_sections):
    """One pair of triangles between every two successive vertical sections in XZ."""
    vertices = [(2 * i, z) for i, section in enumerate(cross_sections) for z in section]
    triangles = []
    for i in range(0, len(vertices) - 2, 2):
        triangles.extend([(i, i + 2, i + 1), (i + 1, i + 2, i + 3)])
    return vertices, triangles


@pytest.mark.parametrize(("points", "faces", "shortest_path"), [
    pytest.param(
        *_strip((0, 1), (0, 1), (0, 1), (0, 1), (0, 1)),
        [(0.25, 0.5), (7.75, 0.5)],
        id="straight",
    ),
    pytest.param(
        [(0, 0), (2, 0), (2, 2), (4, -2)],
        [(0, 1, 2), (1, 3, 2)],
        [(0.75, 0.5), (2, 0), (3, -0.75)],
        id="concave-corner",
    ),
    pytest.param(
        [(0, 4), (4, 4), (2, 2), (4, 2), (0, 0), (2, 0)],
        [(4, 5, 2), (0, 4, 2), (0, 2, 1), (2, 3, 1)],
        [(1.5, 0.5), (2, 2), (3.5, 2.4)],
        id="L-bend",
    ),
    pytest.param(
        [(0, 2), (4, 2), (0, 0), (2, 1.5), (4, 0)],
        [(0, 2, 3), (0, 3, 1), (3, 4, 1)],
        [(0.5, 0.5), (2, 1.5), (3.5, 0.5)],
        id="narrow-gap",
    ),
    pytest.param(
        [(0, 4), (1, 4), (1, 1), (3, 1), (3, 4), (4, 4), (4, 0), (0, 0)],
        [(0, 2, 1), (0, 7, 2), (7, 3, 2), (7, 6, 3), (3, 6, 5), (3, 5, 4)],
        [(0.5, 3.8), (1, 1), (3, 1), (3.5, 3.8)],
        id="U-bend",
    ),
    pytest.param(
        *_strip((-1, 1), (1, 2), (-2, -1), (1, 2), (-2, -1), (-1, 1)),
        [(0.25, 0), (2, 1), (4, -1), (6, 1), (8, -1), (9.75, 0)],
        id="alternating-turns",
    ),
])
def test_corridor_route_follows_shared_edges_and_only_turns_at_obstacles(points, faces, shortest_path):
    vertices = np.array([_xz(*point) for point in points])
    triangles = np.array(faces, dtype=np.int32)
    expected = [_xz(*point) for point in shortest_path]
    start, end = expected[0], expected[-1]
    region = RegionGraph.from_mesh(vertices, triangles)

    # Each corridor has just one route. Faces are numbered from entrance to exit.
    route = region.find_path(start, end)
    assert route == list(range(len(faces)))
    portals = get_portals_from_path(route, triangles, vertices, region.neighbors)
    for (a, b), portal in zip(pairwise(route), portals, strict=True):
        shared = set(faces[a]) & set(faces[b])
        assert {tuple(p) for p in portal} == {tuple(vertices[i]) for i in shared}, (a, b)
    for (left, right), (next_left, next_right) in pairwise(portals):
        assert np.array_equal(left, next_left) or np.array_equal(right, next_right), (
            "The shared endpoint changed side", left, right, next_left, next_right,
        )

    visible = navmesh_line_of_sight(start, end, route[0], triangles, vertices, region.neighbors)
    assert visible is (len(expected) == 2)
    np.testing.assert_allclose(funnel_algorithm(start, end, portals), expected, atol=1e-6)

"""Triangle lookup, graph traversal and local-space navmesh ray tests."""

import numpy as np
import pytest

from termin.navmesh.pathfinding import (
    NavMeshGraph,
    RegionGraph,
    astar_triangles,
    build_adjacency,
    find_triangle_containing_point,
    point_in_triangle_2d,
)
from termin.navmesh.pathfinding_world_component import _ray_triangle_intersect


FLOOR = [(0, 0, 0), (1, 0, 0), (0.5, 0, 1)]


def test_adjacency_indexes_each_shared_edge_and_ignores_vertex_contacts():
    # The first three triangles form a fan. The fourth touches only its tip.
    triangles = np.array([(0, 1, 2), (0, 2, 3), (0, 3, 1), (0, 4, 5)], dtype=np.int32)
    np.testing.assert_array_equal(build_adjacency(triangles), [
        [2, -1, 1],
        [0, -1, 2],
        [1, -1, 0],
        [-1, -1, -1],
    ])


@pytest.mark.parametrize(("point", "inside"), [
    pytest.param((0.5, 0.5), True, id="inside"),
    pytest.param((0.5, 0), True, id="edge"),
    pytest.param((2, 2), False, id="outside"),
])
def test_triangle_contains_its_boundary_in_either_winding(point, inside):
    assert point_in_triangle_2d(*point, 0, 0, 1, 0, 0.5, 1) is inside
    assert point_in_triangle_2d(*point, 0, 0, 0.5, 1, 1, 0) is inside


def test_triangle_lookup_selects_the_closest_surface_within_tolerance():
    floor = np.array(FLOOR, dtype=np.float32)
    vertices = np.vstack((floor, floor + [0, 0.5, 0]))
    triangles = np.array([(0, 1, 2), (3, 4, 5)], dtype=np.int32)

    def locate(x, y, z):
        return find_triangle_containing_point(np.array([x, y, z]), vertices, triangles)

    assert locate(0.5, 0, 0.3) == 0
    assert locate(0.5, 0.4, 0.3) == 1
    assert locate(0.5, 2, 0.3) == -1
    assert locate(5, 0, 5) == -1


def test_astar_prefers_the_shorter_route_over_the_first_neighbor():
    # Triangle 1 requires a detour, while 2 lies between 0 and 3.
    neighbors = np.array([(1, 2, -1), (0, 3, -1), (0, 3, -1), (1, 2, -1)], dtype=np.int32)
    centroids = np.array([(0, 0, 0), (1, 0, 5), (1, 0, 0), (2, 0, 0)], dtype=np.float32)
    assert astar_triangles(0, 0, neighbors, centroids) == [0]
    assert astar_triangles(0, 3, neighbors, centroids) == [0, 2, 3]


def test_region_graph_builds_triangle_data_and_routes_between_points():
    vertices = np.array([*FLOOR, (1.5, 0, 0.5)], dtype=np.float32)
    triangles = np.array([(0, 1, 2), (1, 3, 2)], dtype=np.int32)
    region = RegionGraph.from_mesh(vertices, triangles, region_id=1)
    assert region.region_id == 1
    np.testing.assert_array_equal(region.neighbors, [[-1, 1, -1], [-1, -1, 0]])
    np.testing.assert_allclose(region.centroids, [[0.5, 0, 1 / 3], [1, 0, 0.5]])

    start = np.array([0.3, 0, 0.3])
    end = np.array([1.2, 0, 0.4])
    outside = np.array([5, 0, 5])
    assert region.find_path(start, end) == [0, 1]

    graph = NavMeshGraph()
    graph.add_region(RegionGraph.from_mesh(vertices + [10, 0, 0], triangles))
    graph.add_region(region)
    assert graph.find_region(start) == 1
    assert graph.find_path(start, end) == [(1, 0), (1, 1)]
    assert graph.find_region(outside) == -1
    assert graph.find_path(start, outside) is None


@pytest.mark.parametrize(("origin", "direction", "expected"), [
    pytest.param((0.5, 5, 0.3), (0, -1, 0), 5, id="hit"),
    pytest.param((5, 5, 5), (0, -1, 0), None, id="miss"),
    pytest.param((0.5, 1, 0.3), (1, 0, 0), None, id="parallel"),
    pytest.param((0.5, 5, 0.3), (0, 1, 0), None, id="behind"),
    pytest.param((0.5, 0, 0.3), (0, -1, 0), None, id="self-hit"),
    pytest.param((0.5, 1e-9, 0.3), (0, -1, 0), None, id="below-epsilon"),
])
def test_raycast_requires_an_intersection_beyond_epsilon(origin, direction, expected):
    distance = _ray_triangle_intersect(
        np.array(origin, dtype=np.float64), np.array(direction, dtype=np.float64),
        *np.array(FLOOR, dtype=np.float32),
    )
    if expected is None:
        assert distance is None
    else:
        assert distance == pytest.approx(expected)

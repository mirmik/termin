"""Tests for native Recast builder component behavior."""

from __future__ import annotations

import numpy as np
import pytest


try:
    from termin.navmesh import DetourQuerySession, RecastNavMeshBuilderComponent
except ImportError as exc:  # pragma: no cover - depends on built SDK availability.
    pytestmark = pytest.mark.skip(reason=str(exc))


def _unit_cube_geometry() -> tuple[np.ndarray, np.ndarray]:
    vertices = np.array(
        [
            [-0.5, -0.5, -0.5],
            [0.5, -0.5, -0.5],
            [0.5, 0.5, -0.5],
            [-0.5, 0.5, -0.5],
            [-0.5, -0.5, 0.5],
            [0.5, -0.5, 0.5],
            [0.5, 0.5, 0.5],
            [-0.5, 0.5, 0.5],
        ],
        dtype=np.float32,
    )
    triangles = np.array(
        [
            [0, 1, 2],
            [0, 2, 3],
            [4, 6, 5],
            [4, 7, 6],
            [0, 4, 5],
            [0, 5, 1],
            [1, 5, 6],
            [1, 6, 2],
            [2, 6, 7],
            [2, 7, 3],
            [3, 7, 4],
            [3, 4, 0],
        ],
        dtype=np.int32,
    )
    return vertices, triangles


def test_recast_builder_reports_empty_poly_mesh_as_failure() -> None:
    builder = RecastNavMeshBuilderComponent()
    builder.cell_size = 0.3
    builder.cell_height = 0.2
    builder.agent_height = 2.0
    builder.agent_radius = 0.5
    builder.agent_max_climb = 0.4
    builder.min_region_area = 8
    builder.merge_region_area = 20
    builder.build_detail_mesh = True

    vertices, triangles = _unit_cube_geometry()
    result = builder.build(vertices, triangles)

    assert not result.success
    assert result.poly_count() == 0
    assert "empty polygon mesh" in result.error


@pytest.mark.parametrize("slope", [0.0, 30.0])
def test_recast_builder_preserves_triangle_area_ids_in_detour_tile(slope) -> None:
    builder = RecastNavMeshBuilderComponent()
    builder.cell_size = 0.2
    builder.cell_height = 0.1
    builder.agent_height = 1.0
    builder.agent_radius = 0.1
    builder.agent_max_climb = 0.5
    builder.agent_max_slope = 45.0
    builder.min_region_area = 0
    builder.merge_region_area = 0
    builder.build_detail_mesh = True

    vertices = np.array(
        [
            [-2.0, 0.0, -2.0],
            [2.0, 0.0, -2.0],
            [2.0, 0.0, 2.0],
            [-2.0, 0.0, 2.0],
        ],
        dtype=np.float32,
    )
    triangles = np.array(
        [
            [0, 2, 1],
            [0, 3, 2],
        ],
        dtype=np.int32,
    )
    areas = np.array([9, 9], dtype=np.uint8)

    # Array inputs are already Y-up. Facing down never produces support,
    # even with a nonzero area ID. The upward ramp needs a sufficient slope limit.
    vertices[:, 1] = vertices[:, 0] * np.tan(np.deg2rad(slope))
    downward = builder.build_with_areas(vertices, triangles[:, ::-1].copy(), areas)
    assert not downward.success and "empty polygon mesh" in downward.error
    if slope:
        builder.agent_max_slope = 20.0
        steep = builder.build(vertices, triangles)
        assert not steep.success and "empty polygon mesh" in steep.error
        builder.agent_max_slope = 40.0

    recast_result = builder.build_with_areas(vertices, triangles, areas)
    assert recast_result.success, recast_result.error

    tile_result = builder.build_detour_tile_data(recast_result)
    assert tile_result.success, tile_result.error

    query = DetourQuerySession()
    assert query.load_tile_data(tile_result.data, "pytest-area-preservation")
    detailed_path = query.find_detailed_path((-1.0, -1.0, 0.2), (1.0, 1.0, 0.2))

    assert detailed_path
    assert {point["area"] for point in detailed_path if point["poly_ref"]} == {9}


def test_query_extent_scalar_properties_adapt_semantic_vector_state():
    query = DetourQuerySession()
    query.query_extent_x = 3.0
    query.query_extent_y = 5.0
    query.query_extent_z = 7.0

    assert query.query_extent_x == 3.0
    assert query.query_extent_y == 5.0
    assert query.query_extent_z == 7.0

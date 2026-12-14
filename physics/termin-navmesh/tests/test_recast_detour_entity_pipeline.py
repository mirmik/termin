"""Artifact-free Recast/Detour pipeline tests for entity geometry."""

from __future__ import annotations

import gc
import json
import uuid

import numpy as np
import pytest


import termin.bootstrap
from termin.colliders.collider_component import ColliderComponent
from termin.geombase import Pose3, Vec3
from termin.mesh.components import MeshComponent
from termin.navmesh import (
    DetourQuerySession,
    MeshSource,
    NavMeshKeeperComponent,
    OffMeshLinkComponent,
    RecastNavMeshBuilderComponent,
    TcNavMesh,
    navmesh_bake_frame_from_transform,
    navmesh_bake_to_world_point,
    navmesh_world_to_bake_point,
)
from termin.scene import Entity, TcScene, TransformKind
from termin.mesh import CubeMesh, TcMesh


@pytest.fixture(scope="module", autouse=True)
def _bootstrap_runtime_component_types():
    termin.bootstrap.bootstrap_player()
    try:
        yield
    finally:
        termin.bootstrap.shutdown_player()


def _configure_builder(builder: RecastNavMeshBuilderComponent) -> None:
    builder.cell_size = 0.2
    builder.cell_height = 0.1
    builder.agent_height = 1.0
    builder.agent_radius = 0.2
    builder.agent_max_climb = 0.5
    builder.agent_max_slope = 45.0
    builder.min_region_area = 0
    builder.merge_region_area = 0
    builder.build_detail_mesh = True


def _attach_cube_mesh(entity: Entity, name_prefix: str) -> MeshComponent:
    mesh_component = MeshComponent()
    mesh_name = f"{name_prefix}-{uuid.uuid4()}"
    mesh_component.mesh = TcMesh.from_mesh3(CubeMesh(size=1.0), mesh_name)
    entity.add_component(mesh_component)
    return mesh_component


def test_result_survives_rebuild_release_and_builder_destruction() -> None:
    builder = RecastNavMeshBuilderComponent()
    _configure_builder(builder)
    vertices = np.array([[-2, 0, -2], [2, 0, -2], [2, 0, 2], [-2, 0, 2]], dtype=np.float32)
    triangles = np.array([[0, 2, 1], [0, 3, 2]], dtype=np.int32)
    first = builder.build_with_areas(vertices, triangles, np.array([9, 9], dtype=np.uint8))
    assert first.success and first.has_detail_mesh()
    count = first.poly_count()
    saved = builder.last_result
    expected = builder.build_detour_tile_data(first).data
    assert count > 0 and expected

    builder.agent_height = 2.0
    builder.agent_radius = 0.3
    builder.agent_max_climb = 0.3
    builder.build_detail_mesh = False
    second = builder.build(vertices * 2, triangles)
    assert second.success and not second.has_detail_mesh()
    assert first.poly_count() == count and first.has_detail_mesh()
    assert builder.build_detour_tile_data(first).data == expected

    builder.free_result(first)
    builder.free_result(first)
    assert not first.success and first.poly_count() == 0 and not first.has_detail_mesh()
    assert not builder.build_detour_tile_data(first).success
    builder.free_result(builder.last_result)
    assert builder.last_result.success and second.poly_count() > 0
    failed = builder.build_from_entity_geometry()
    assert not failed.success and builder.last_result.error == failed.error
    del builder
    gc.collect()
    other = RecastNavMeshBuilderComponent()
    assert saved.success and saved.poly_count() == count and saved.has_detail_mesh()
    assert other.build_detour_tile_data(saved).data == expected
    assert other.build_detour_tile_data(second).success


def test_result_retains_links_from_its_own_geometry() -> None:
    root = Entity("navmesh_link_snapshot")
    root.transform.set_local_scale(5.0, 5.0, 0.3)
    builder = RecastNavMeshBuilderComponent()
    root.add_component(builder)
    _configure_builder(builder)
    _attach_cube_mesh(root, "navmesh-link-snapshot")
    link = OffMeshLinkComponent()
    link.start_local = Vec3(-0.2, 0, 0.5)
    link.end_local = Vec3(0.2, 0, 0.5)
    link.stable_user_id = 17
    root.add_component(link)
    first = builder.build_from_entity_geometry()
    expected = builder.build_detour_tile_data(first).data
    assert first.success and expected
    link.enabled = False
    second = builder.build_from_entity_geometry()
    without_link = builder.build_detour_tile_data(second)
    assert without_link.success and len(without_link.data) < len(expected)
    assert builder.build_detour_tile_data(first).data == expected


def _build_query_session(builder: RecastNavMeshBuilderComponent) -> DetourQuerySession:
    recast_result = builder.build_from_entity_geometry()
    assert recast_result.success, recast_result.error
    assert recast_result.poly_count() > 0

    tile_result = builder.build_detour_tile_data(recast_result)
    assert tile_result.success, tile_result.error
    assert tile_result.data_size() > 0
    assert isinstance(tile_result.data, bytes)

    query = DetourQuerySession()
    assert query.load_tile_data(tile_result.data, "pytest-in-memory")
    assert query.is_ready()
    return query


def _assert_query_path(query: DetourQuerySession, start: tuple[float, float, float],
                       end: tuple[float, float, float]) -> None:
    start_closest = query.closest_point(start)
    end_closest = query.closest_point(end)
    assert start_closest.success
    assert start_closest.over_poly
    assert end_closest.success
    assert end_closest.over_poly

    path = query.find_path(start, end)
    assert len(path) == 2
    assert path[0][0] == pytest.approx(start[0])
    assert path[0][1] == pytest.approx(start[1])
    assert path[-1][0] == pytest.approx(end[0])
    assert path[-1][1] == pytest.approx(end[1])


@pytest.mark.parametrize(("scale_x", "limit"), [(5.0, 45.0), (-5.0, 45.0), (5.0, 0.0), (5.0, 90.0)])
def test_scaled_translated_cube_keeps_scale_in_bake_space_pathfinding(scale_x, limit, capfd) -> None:
    root = Entity("navmesh_scaled_root")
    root.transform.set_local_position(Vec3(10.0, 20.0, 0.0))
    root.transform.set_local_scale(scale_x, 5.0, 0.3)

    builder = RecastNavMeshBuilderComponent()
    root.add_component(builder)
    _configure_builder(builder)
    builder.agent_max_slope = limit
    _attach_cube_mesh(root, "navmesh-scaled-root-cube")

    query = _build_query_session(builder)

    # Only the two top triangles pass classification, even for a mirrored mesh.
    # Check the final height too, since the underside has the same footprint.
    out, err = capfd.readouterr()
    assert "Walkable triangles: 2 / 12" in out + err
    closest = query.closest_point((0.0, 0.0, 0.2))
    assert closest.success and closest.point[2] == pytest.approx(0.15, abs=builder.cell_height)

    _assert_query_path(
        query,
        start=(-1.5, -1.5, 0.2),
        end=(1.5, 1.5, 0.2),
    )


def test_world_space_query_uses_builder_pose_frame() -> None:
    root = Entity("navmesh_world_space_root")
    root.transform.set_local_position(Vec3(10.0, 20.0, 0.0))
    root.transform.set_local_rotation(Pose3.rotateZ(1.5707963267948966).ang)
    root.transform.set_local_scale(5.0, 5.0, 0.3)

    builder = RecastNavMeshBuilderComponent()
    root.add_component(builder)
    _configure_builder(builder)
    _attach_cube_mesh(root, "navmesh-world-space-cube")

    query = _build_query_session(builder)
    bake_frame = navmesh_bake_frame_from_transform(root.transform)

    bake_start = (-1.5, -1.5, 0.2)
    bake_end = (1.5, 1.5, 0.2)
    world_start = navmesh_bake_to_world_point(bake_frame, bake_start)
    world_end = navmesh_bake_to_world_point(bake_frame, bake_end)

    assert navmesh_world_to_bake_point(bake_frame, world_start) == pytest.approx(bake_start)
    assert navmesh_world_to_bake_point(bake_frame, world_end) == pytest.approx(bake_end)

    bake_closest = query.closest_point(bake_start)
    world_closest = query.closest_point_world(bake_frame, world_start)
    assert world_closest.success
    assert world_closest.over_poly
    assert bake_closest.success
    assert world_closest.point == pytest.approx(
        navmesh_bake_to_world_point(bake_frame, bake_closest.point)
    )

    bake_path = query.find_path(bake_start, bake_end)
    world_path = query.find_path_world(bake_frame, world_start, world_end)
    assert len(world_path) == len(bake_path) == 2
    for world_point, bake_point in zip(world_path, bake_path, strict=True):
        assert world_point == pytest.approx(navmesh_bake_to_world_point(bake_frame, bake_point))


def test_descendant_mesh_source_keeps_child_transform_scale() -> None:
    root = Entity("navmesh_descendant_root")
    root.transform.set_local_position(Vec3(10.0, 20.0, 0.0))

    builder = RecastNavMeshBuilderComponent()
    root.add_component(builder)
    _configure_builder(builder)
    builder.mesh_source = MeshSource.AllDescendants.value

    child = root.create_child("navmesh_descendant_cube")
    child.transform.set_local_position(Vec3(2.0, 0.0, 0.0))
    child.transform.set_local_scale(4.0, 4.0, 0.3)
    _attach_cube_mesh(child, "navmesh-descendant-cube")

    query = _build_query_session(builder)

    _assert_query_path(
        query,
        start=(0.5, -1.0, 0.2),
        end=(3.5, 1.0, 0.2),
    )


def test_descendant_mesh_source_preserves_affine_promoted_geometry() -> None:
    root = Entity("navmesh_affine_root")
    root.transform.set_local_scale(4.0, 2.0, 0.3)

    builder = RecastNavMeshBuilderComponent()
    root.add_component(builder)
    _configure_builder(builder)
    builder.mesh_source = MeshSource.AllDescendants.value

    child = root.create_child("navmesh_affine_cube")
    child.transform.set_local_rotation(Pose3.rotateZ(0.7853981633974483).ang)
    _attach_cube_mesh(child, "navmesh-affine-cube")

    assert child.transform.kind == TransformKind.Affine
    query = _build_query_session(builder)

    _assert_query_path(
        query,
        start=(-1.0, 0.0, 0.2),
        end=(1.0, 0.0, 0.2),
    )


def test_current_mesh_source_does_not_implicitly_use_child_geometry() -> None:
    root = Entity("navmesh_current_mesh_root")
    builder = RecastNavMeshBuilderComponent()
    root.add_component(builder)
    _configure_builder(builder)
    builder.mesh_source = MeshSource.CurrentMesh.value

    child = root.create_child("navmesh_current_mesh_child")
    child.transform.set_local_scale(4.0, 4.0, 0.3)
    _attach_cube_mesh(child, "navmesh-current-mesh-child-cube")

    result = builder.build_from_entity_geometry()
    assert not result.success
    assert result.error == "no mesh geometry found"


def test_obstacle_layers_carve_shared_ground_and_preserve_canopy_passage() -> None:
    scene = TcScene.create("warehouse-navmesh")
    try:
        root = scene.create_entity("Ground")
        root.transform.set_local_position(Vec3(10, 20, 0))
        root.transform.set_local_rotation(Pose3.rotateZ(0.35).ang)
        floor = _attach_cube_mesh(root, "warehouse-ground")
        floor.deserialize_data({"mesh_offset_enabled": True, "mesh_offset_scale": [16.0, 16.0, 0.4]})

        builder = RecastNavMeshBuilderComponent()
        root.add_component(builder)
        _configure_builder(builder)
        assert builder.walkable_layer_mask == (1 << 64) - 1
        assert builder.obstacle_layer_mask == 0
        builder.walkable_layer_mask = 1 << root.layer

        warehouse = root.create_child("Warehouse")
        warehouse.layer = 63
        warehouse.transform.set_local_position(Vec3(0, 0, 1.5))
        warehouse.transform.set_local_rotation(Pose3.rotateZ(0.45).ang)
        warehouse.transform.set_local_scale(4.0, 3.0, 3.0)
        _attach_cube_mesh(warehouse, "warehouse-visible-roof")
        hull = ColliderComponent()
        hull.collider_type = "ConvexHull"
        hull.convex_hull_mesh_source = "MeshComponent"
        warehouse.add_component(hull)

        canopy = root.create_child("Open canopy roof")
        canopy.layer = warehouse.layer
        canopy.transform.set_local_position(Vec3(0, 5, 3))
        _attach_cube_mesh(canopy, "canopy-visible-roof")
        ceiling = ColliderComponent()
        ceiling.box_size = (4.0, 2.0, 0.4)
        canopy.add_component(ceiling)

        center = (0.0, 0.0, 0.2)
        builder.mesh_source = MeshSource.AllDescendants.value
        assert _build_query_session(builder).closest_point(center).over_poly

        builder.obstacle_layer_mask = 1 << warehouse.layer
        builder.mesh_source = MeshSource.CurrentMesh.value
        assert _build_query_session(builder).closest_point(center).over_poly

        builder.mesh_source = MeshSource.AllDescendants.value
        saved = builder.serialize_data()
        assert saved["obstacle_layer_mask"] == "0x8000000000000000"
        builder.walkable_layer_mask = 0
        builder.obstacle_layer_mask = 0
        builder.deserialize_data(saved)
        assert builder.walkable_layer_mask == 1 << root.layer
        assert builder.obstacle_layer_mask == 1 << warehouse.layer

        query = _build_query_session(builder)
        query.query_extent_z = 0.4
        assert not query.closest_point(center).over_poly
        assert not query.closest_point((0.0, 0.0, 3.0)).over_poly
        path = query.find_path((-6.0, 0.0, 0.2), (6.0, 0.0, 0.2))
        assert len(path) > 2
        assert path[0][:2] == pytest.approx((-6.0, 0.0))
        assert path[-1][:2] == pytest.approx((6.0, 0.0))
        _assert_query_path(query, start=(-3.0, 5.0, 0.2), end=(3.0, 5.0, 0.2))

        hull.enabled = False
        assert _build_query_session(builder).closest_point(center).over_poly
    finally:
        scene.destroy()


def test_entity_bake_and_legacy_action_share_the_asset_format(tmp_path) -> None:
    scene = TcScene.create("bake-probe")
    try:
        root = scene.create_entity("Floor")
        root.transform.set_local_scale(5.0, 5.0, 0.3)
        builder = RecastNavMeshBuilderComponent()
        root.add_component(builder)
        _configure_builder(builder)
        _attach_cube_mesh(root, "bake-probe-cube")
        explicit = tmp_path / "trial" / "Floor-Human.navmesh"
        resource_uuid = "floor-detour-probe"

        keeper = root.get_component(NavMeshKeeperComponent)
        assert keeper is not None
        assert builder.bake_detour_asset(explicit, resource_uuid) == resource_uuid
        resource = TcNavMesh.from_uuid(resource_uuid)
        assert resource.is_valid and not resource.is_loaded
        assert keeper.navmesh_uuid == ""

        keeper.navmesh_uuid = resource_uuid
        scene.source_path = str(tmp_path / "Demo.scene")
        builder.build_from_entity()
        implicit = tmp_path / "navmeshes" / "Demo" / explicit.name
        assert implicit.read_bytes() == explicit.read_bytes()
        assert implicit.with_suffix(".navmesh.meta").read_bytes() == explicit.with_suffix(".navmesh.meta").read_bytes()
        assert json.loads(explicit.read_bytes())["source_entity_uuid"] == root.uuid
        assert keeper.navmesh_uuid == resource_uuid
    finally:
        scene.destroy()

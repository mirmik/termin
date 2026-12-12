"""The scene uses world coordinates. Inspector actions use the owner's frame."""

import math
import uuid

import numpy as np
import pytest

import termin.bootstrap
from termin.geombase import Pose3, Vec3
from termin.inspect import InspectRegistry
from termin.mesh import CubeMesh, TcMesh
from termin.mesh.components import MeshComponent
from termin.render_components import MeshRenderer
from termin.scene import TcScene
from termin.voxels import VoxelPersistence, voxelize_scene
from termin_voxel_components.voxelize_enums import VoxelizeMode, VoxelizeSource
from termin_voxel_components.voxelizer_component import VoxelizerComponent


@pytest.fixture(scope="module", autouse=True)
def runtime():
    termin.bootstrap.bootstrap_player()
    try:
        yield
    finally:
        termin.bootstrap.shutdown_player()


@pytest.fixture
def assembly():
    scene = TcScene.create("Voxelization")
    try:
        root = scene.create_entity("Carrier")
        root.transform.set_local_position(Vec3(10, 20, 1))
        root.transform.set_local_rotation(Pose3.rotateZ(math.pi / 2).ang)
        child = root.create_child("Plate")
        child.transform.set_local_position(Vec3(2, 0, 0))
        child.transform.set_local_scale(2, 1, 1)
        shape = MeshComponent()
        child.add_component(shape)
        shape.set_generated_mesh(TcMesh.from_mesh3(CubeMesh(size=1), str(uuid.uuid4())))
        fields = InspectRegistry.instance()
        fields.set(shape, "mesh_offset_enabled", True)
        fields.set(shape, "mesh_offset_position", [1.0, 0.0, 0.0])
        yield scene, root, child
    finally:
        scene.destroy()


def test_scene_uses_visible_geometry_in_world_space(assembly):
    scene, _, child = assembly
    events = []
    grid = voxelize_scene(
        scene, cell_size=0.5, padding=0.25,
        progress_callback=lambda current, total: events.append((current, total)),
    )
    # The centre moves from x=4 in the carrier to y=24 in the scene.
    np.testing.assert_allclose(grid.origin, (9, 22.5, 0))
    assert grid.voxel_count > 0
    assert events == [(0, 1), (1, 1)]
    child.add_component(MeshRenderer())
    with_renderer = voxelize_scene(scene, cell_size=0.5, padding=0.25)
    assert set(with_renderer.iter_non_empty()) == set(grid.iter_non_empty())
    child.visible = False
    assert voxelize_scene(scene).voxel_count == 0


def test_inspector_keeps_child_and_mesh_offsets_in_root_space(assembly, tmp_path):
    _, root, child = assembly
    child.add_component(MeshRenderer())
    action = VoxelizerComponent(
        cell_size=0.5, output_path=str(tmp_path / "plate"),
        voxelize_mode=VoxelizeMode.FULL_GRID,
    )
    root.add_component(action)
    assert not action.voxelize()
    action.voxelize_source = VoxelizeSource.ALL_DESCENDANTS
    assert action.voxelize()
    grid = VoxelPersistence.load(tmp_path / "plate.voxels")
    assert set(grid.iter_non_empty()) == {
        (x, y, z, 1) for x in range(6, 11) for y in range(-1, 2) for z in range(-1, 2)
    }


def test_native_surface_has_normals_on_both_meshes(assembly, tmp_path):
    _, root, _ = assembly
    shape = MeshComponent()
    root.add_component(shape)
    shape.mesh = TcMesh.from_mesh3(CubeMesh(size=1), str(uuid.uuid4()))
    action = VoxelizerComponent(
        cell_size=0.25, output_path=str(tmp_path / "two.voxels"),
        voxelize_mode=VoxelizeMode.WITH_NORMALS,
        voxelize_source=VoxelizeSource.ALL_DESCENDANTS,
    )
    root.add_component(action)
    assert action.voxelize()
    grid = VoxelPersistence.load(tmp_path / "two.voxels")
    xs = {x for x, _, _ in grid.surface_normals}
    assert min(xs) < 0 and max(xs) >= 20
    assert {v for _, _, _, v in grid.iter_non_empty()} == {2}


def test_voxel_navmesh_action_reads_resource_payload(assembly, tmp_path):
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin.navmesh.persistence import NavMeshPersistence
    from termin_assets import set_resource_manager_factory

    _, root, _ = assembly
    manager = DefaultResourceManager()
    set_resource_manager_factory(lambda: manager)
    try:
        action = VoxelizerComponent(
            grid_name="deck", cell_size=0.25, output_path=str(tmp_path / "deck"),
            navmesh_output_path=str(tmp_path / "walk"),
            voxelize_mode=VoxelizeMode.WITH_NORMALS,
            voxelize_source=VoxelizeSource.ALL_DESCENDANTS,
        )
        root.add_component(action)
        assert action.voxelize()
        manager.register_voxel_grid("deck", VoxelPersistence.load(tmp_path / "deck.voxels"))
        assert action.build_navmesh()
        assert NavMeshPersistence.load(tmp_path / "walk.navmesh").polygon_count() > 0
    finally:
        set_resource_manager_factory(None)
        manager.clear_runtime_state()


def test_polygon_builder_from_subtree_registers_and_saves(assembly, tmp_path):
    from termin.artifacts import ArtifactStore, current_artifact_store, set_artifact_store
    from termin.navmesh.builder_component import NavMeshBuilderComponent
    from termin.navmesh.registry import NavMeshRegistry

    scene, root, _ = assembly
    store = ArtifactStore(tmp_path)
    previous = current_artifact_store()
    set_artifact_store(store)
    try:
        builder = NavMeshBuilderComponent(
            cell_size=0.125, voxelize_source=VoxelizeSource.ALL_DESCENDANTS,
        )
        root.add_component(builder)
        assert builder.build()
        entry = NavMeshRegistry.for_scene(scene).get_for_source(builder.agent_type_name, root.uuid)
        assert entry is not None
        assert entry[0].polygon_count() > 0
        assert store.read_scene_artifact(
            scene_name=scene.name, entity_uuid=root.uuid,
            component_type="NavMeshBuilderComponent",
            artifact_name=f"navmesh_{builder.agent_type_name}",
        )
    finally:
        NavMeshRegistry.clear_instance(scene.uuid)
        set_artifact_store(previous)


def test_temporary_voxel_display_follows_replaced_grid(assembly):
    from termin.voxels import VoxelGrid, VoxelGridComponent

    _, root, _ = assembly
    component = VoxelGridComponent()
    root.add_component(component)
    component.on_scene_active()
    try:
        component.grid.set(0, 0, 0, 1)
        component.update(0)
        assert root.get_component(MeshComponent).mesh.triangle_count == 12
        component.grid = VoxelGrid()
        component.update(0)
        assert root.get_component(MeshComponent) is None
        assert root.get_component(MeshRenderer) is None
    finally:
        component.on_scene_inactive()

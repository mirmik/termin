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

"""Input checks for the native grid, including the independent native chunk API."""

import base64
import gzip

import numpy as np
import pytest

from termin.voxels._voxels_native import (
    CHUNK_SIZE,
    VOXEL_SURFACE,
    VoxelChunk,
    VoxelGrid,
    triangle_aabb_intersect,
)

VERTICES = np.array([[0.1, 0.1, 0.1], [1.5, 0.1, 0.1], [0.1, 1.5, 0.1]])
TRIANGLES = np.array([[0, 1, 2]], dtype=np.int32)


@pytest.mark.parametrize("size", [0.0, -0.5, np.inf, -np.inf, np.nan])
def test_cell_size_checked_for_both_construction_paths(size):
    with pytest.raises(ValueError, match="cell_size"):
        VoxelGrid(cell_size=size)
    with pytest.raises(ValueError, match="cell_size"):
        VoxelGrid.deserialize({"cell_size": size})


@pytest.mark.parametrize("origin", [(1, 2), [1, 2, 3, 4], (np.nan, 0, 0), np.zeros((1, 3))])
def test_origin_checked_for_both_construction_paths(origin):
    with pytest.raises(ValueError, match="origin|three|shape"):
        VoxelGrid(origin=origin)
    with pytest.raises(ValueError, match="origin|three|shape"):
        VoxelGrid.direct_deserialize({"origin": origin})


@pytest.mark.parametrize("shape", [(), (0,), (2,), (4,), (1, 3), (3, 1)])
def test_vector_shape_checked_before_access(shape):
    bad = np.zeros(shape)
    grid = VoxelGrid()
    normal = np.array([0.0, 0.0, 1.0])
    grid.add_surface_normal(0, 0, 0, normal)
    for operation in (grid.world_to_voxel, grid.get_at_world):
        with pytest.raises(ValueError, match="shape"):
            operation(bad)
    with pytest.raises(ValueError, match="shape"):
        grid.set_at_world(bad, 1)
    with pytest.raises(ValueError, match="shape"):
        grid.add_surface_normal(0, 0, 0, bad)
    with pytest.raises(ValueError, match="shape"):
        grid.set_surface_normals(0, 0, 0, [normal, bad])
    with pytest.raises(ValueError, match="shape"):
        triangle_aabb_intersect(normal, normal, normal, normal, bad)
    assert grid.voxel_count == 0
    np.testing.assert_array_equal(grid.get_surface_normals(0, 0, 0), [normal])


@pytest.mark.parametrize("shape", [(), (3,), (3, 2), (1, 3, 1)])
def test_mesh_shape_checked_even_without_surface_cells(shape):
    grid = VoxelGrid()
    for operation in (grid.voxelize_mesh, grid.compute_surface_normals):
        with pytest.raises(ValueError, match="vertices"):
            operation(np.zeros(shape), TRIANGLES)
        with pytest.raises(ValueError, match="triangles"):
            operation(VERTICES, np.zeros(shape, dtype=np.int32))
    assert grid.voxel_count == 0


@pytest.mark.parametrize("index", [-1, 3, 2**32, 2**64 - 1])
def test_invalid_second_triangle_leaves_cells_and_normals_untouched(index):
    grid = VoxelGrid(cell_size=1)
    grid.set(0, 0, 0, VOXEL_SURFACE)
    grid.add_surface_normal(0, 0, 0, np.array([1.0, 0.0, 0.0]))
    before_cells = grid.iter_non_empty()
    before_normals = grid.get_surface_normals(0, 0, 0)
    triangles = np.array([[0, 1, 2], [0, index, 2]], dtype=np.uint64 if index >= 0 else np.int32)
    for operation in (grid.voxelize_mesh, grid.compute_surface_normals):
        with pytest.raises(ValueError, match="triangle 1"):
            operation(VERTICES, triangles)
        assert grid.iter_non_empty() == before_cells
        np.testing.assert_array_equal(grid.get_surface_normals(0, 0, 0), before_normals)


@pytest.mark.parametrize("coordinate", [np.nan, np.inf, 1e100])
def test_invalid_position_is_rejected_before_voxel_conversion(coordinate):
    grid = VoxelGrid(cell_size=1)
    point = np.array([0, 0, coordinate])
    with pytest.raises(ValueError, match="position"):
        grid.set_at_world(point, 1)
    with pytest.raises(ValueError, match="position"):
        grid.voxelize_mesh(np.vstack([VERTICES, point]), np.array([[0, 1, 2], [0, 1, 3]]))
    assert grid.chunk_count == 0


@pytest.mark.parametrize("dtype", [np.int32, np.int64, np.uint32, np.uint64])
def test_valid_strided_inputs_and_grid_roundtrip(dtype):
    grid = VoxelGrid(cell_size=1, origin=np.zeros(3, dtype=np.float32))
    assert grid.voxelize_mesh(np.empty((0, 3)), np.empty((0, 3), dtype=dtype)) == 0
    vertices = np.repeat(VERTICES, 2, axis=1)[:, ::2]
    faces = np.array([[0, 9, 1, 9, 2, 9]], dtype=dtype)[:, ::2]
    vertices.flags.writeable = faces.flags.writeable = False
    assert grid.voxelize_mesh(vertices, faces, VOXEL_SURFACE) > 0
    assert grid.compute_surface_normals(vertices, faces) > 0
    restored = VoxelGrid.deserialize(grid.serialize())
    assert restored.get_at_world(np.zeros(3)) == VOXEL_SURFACE
    np.testing.assert_allclose(restored.get_surface_normal(0, 0, 0), [0, 0, 1])


@pytest.mark.parametrize("size", [0, CHUNK_SIZE**3 - 1, CHUNK_SIZE**3 + 1])
def test_chunk_payload_has_exact_length(size):
    payload = {"data": base64.b64encode(gzip.compress(bytes(size))).decode("ascii")}
    with pytest.raises(ValueError, match="4096 bytes"):
        VoxelChunk.deserialize(payload)
    for restore in (VoxelGrid.deserialize, VoxelGrid.direct_deserialize):
        with pytest.raises(ValueError, match="4096 bytes"):
            restore({"chunks": {"0,0,0": payload}})


def test_native_chunk_rejects_out_of_range_coordinates_before_flattening():
    chunk = VoxelChunk()
    chunk.set(0, 1, 0, 255)
    for point in [(CHUNK_SIZE, 0, 0), (-1, 1, 0), (0, 0, CHUNK_SIZE)]:
        with pytest.raises(IndexError, match="local coordinates"):
            chunk.set(*point, 3)
        with pytest.raises(IndexError, match="local coordinates"):
            chunk.get(*point)
    assert VoxelChunk.deserialize(chunk.serialize()).iter_non_empty() == [(0, 1, 0, 255)]


@pytest.mark.parametrize("key", ["1,2", "0,0,0,0", "0,1,2x", "2147483647,0,0"])
def test_chunk_key_checked_before_computing_global_index(key):
    with pytest.raises(ValueError, match="indices|index"):
        VoxelGrid.deserialize({"chunks": {key: VoxelChunk().serialize()}})


def test_python_mesh_paths_reject_invalid_faces_before_changes():
    from types import SimpleNamespace

    from termin.voxels.native_voxelizer import voxelize_mesh_native
    from termin.voxels.voxelizer import MeshVoxelizer

    grid = VoxelGrid(cell_size=1)
    grid.set(0, 0, 0, VOXEL_SURFACE)
    voxelizer = MeshVoxelizer(grid)
    mesh = SimpleNamespace(vertices=VERTICES, triangles=np.array([[0, 1, 2], [0, -1, 1]]))
    with pytest.raises(ValueError, match="index"):
        voxelizer.voxelize_mesh(mesh)
    with pytest.raises(ValueError, match="index"):
        voxelizer.compute_surface_normals(mesh, {(0, 0, 0)})
    assert grid.iter_non_empty() == [(0, 0, 0, VOXEL_SURFACE)]
    assert not grid.surface_normals

    mesh.triangles = np.array([[0, 1, 2**32]], dtype=np.int64)
    with pytest.raises(ValueError, match="index"):
        voxelize_mesh_native(mesh)

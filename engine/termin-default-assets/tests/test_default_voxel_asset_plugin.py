from pathlib import Path

from termin.default_assets.voxels.asset import VoxelGridAsset
from termin.voxels._voxels_native import TcVoxelGrid, VoxelGridHandle
from termin.voxels.grid import VoxelGrid


def test_voxel_grid_asset_wraps_grid() -> None:
    grid = VoxelGrid(name="source_grid")

    asset = VoxelGridAsset.from_grid(grid, source_path="/tmp/source.voxels")

    assert asset.name == "source_grid"
    assert asset.grid is grid
    assert asset.source_path == Path("/tmp/source.voxels")
    by_name = TcVoxelGrid.from_name(asset.name)
    by_uuid = TcVoxelGrid.from_uuid(asset.uuid)
    assert VoxelGridHandle is TcVoxelGrid
    assert by_name.is_valid and by_uuid.is_valid
    assert by_name.uuid == by_uuid.uuid == asset.uuid
    assert by_uuid.grid.get(0, 0, 0) == grid.get(0, 0, 0)

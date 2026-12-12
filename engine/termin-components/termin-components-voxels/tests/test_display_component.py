import subprocess
import sys
import textwrap

import pytest

from termin_voxel_components.display_component import VoxelDisplayComponent


def test_voxel_display_authored_colors_decode_rgb_and_preserve_alpha() -> None:
    linear = VoxelDisplayComponent._authored_color_to_linear((0.5, 0.5, 0.5, 0.5))

    assert linear == pytest.approx((0.21404114, 0.21404114, 0.21404114, 0.5))


def test_voxel_display_roundtrip_requests_grid_only_on_activation() -> None:
    program = textwrap.dedent("""
        from termin.base import clear_resource_loader, set_resource_loader
        from termin.bootstrap import bootstrap_player, shutdown_player
        from termin.engine import SceneMode
        from termin.scene import TcScene
        from termin.voxels import TcVoxelGrid
        from termin.voxels.grid import VoxelGrid
        from termin_voxel_components.display_component import VoxelDisplayComponent

        bootstrap_player()
        authored = TcScene.create("authored voxels")
        restored = TcScene.create("restored voxels")
        grid = TcVoxelGrid.declare("cold-voxel-display-grid", "Cold grid")
        reads = []
        def load(uuid):
            reads.append(uuid)
            return grid.set_grid(VoxelGrid(name="Loaded voxels"))
        set_resource_loader(load)
        try:
            owner = authored.create_entity("Grid")
            owner.add_component(VoxelDisplayComponent(grid_name=grid.name))
            payload = authored.serialize()
            data = payload["entities"][0]["components"][0]["data"]
            assert data["voxel_grid"]["uuid"] == grid.uuid
            restored.load_from_data(payload)
            display = restored.find_entity_by_name("Grid").get_component(VoxelDisplayComponent)
            assert display.voxel_grid.uuid == grid.uuid
            assert display.phase_mask != 0
            assert not grid.is_loaded and reads == []
            restored.set_mode(SceneMode.STOP)
            assert grid.is_loaded and reads == [grid.uuid]
            restored.set_mode(SceneMode.INACTIVE)
            restored.set_mode(SceneMode.PLAY)
            assert reads == [grid.uuid]
        finally:
            clear_resource_loader()
            restored.destroy()
            authored.destroy()
            shutdown_player()
    """)
    subprocess.run([sys.executable, "-c", program], check=True)

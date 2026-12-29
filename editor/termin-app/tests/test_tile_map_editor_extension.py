import json
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock
from uuid import uuid4

import pytest

from termin.base import MouseButton
from termin.default_assets.render import tile_map_plugin
from termin.editor._editor_native import ViewportPointerEvent
from termin.editor_core.tile_map_editor_extension import TileMapEditorExtension, cell_under_ray
from termin.editor_native.tile_map_extension import project_native_tile_map_extension
from termin.geombase import Affine3d, Basis3d, Quat, Ray3, Vec2f, Vec3
from termin.render_components import TcTileMapAsset, TcTileSetAsset, TileMapRenderer2D


def test_tile_map_ray_hits_rotated_scaled_map_with_negative_cells():
    basis = Basis3d.from_quat(Quat.from_axis_angle(Vec3.unit_x(), 0.9)) @ Basis3d.scaling(2.0, 3.0, 4.0)
    pose = Affine3d(basis, Vec3(4.0, 5.0, 6.0))
    origin = pose.transform_point(Vec3(-0.2, -2.0, 1.2))
    direction = pose.transform_vector(Vec3.unit_y()).normalized()
    assert cell_under_ray(Ray3(origin, direction), pose, (0.5, 0.75)) == (-1, 1)
    assert cell_under_ray(Ray3(origin, -direction), pose, (0.5, 0.75)) is None
    assert cell_under_ray(Ray3(origin, Vec3.unit_x()), pose, (0.5, 0.75)) is None


@pytest.fixture
def tile_map(tmp_path, scene, extension_context, request):
    palette = TcTileSetAsset.declare(str(uuid4()), "Palette")
    request.addfinalizer(palette.unload)
    assert palette.load_json(json.dumps({
        "format": "termin.tileset", "version": 1,
        "tiles": [
            {"id": tile, "sprite": {"type": "uuid", "kind": "sprite_asset", "uuid": tile}}
            for tile in ("brick", "grass")
        ],
    }))
    asset = TcTileMapAsset.declare(str(uuid4()), "Map", str(tmp_path / "Map.tilemap"))
    request.addfinalizer(asset.unload)
    assert asset.load_json(json.dumps({
        "format": "termin.tilemap", "version": 1,
        "tileset": {"type": "uuid", "kind": "tile_set_asset", "uuid": palette.uuid},
        "cell_size": [1, 1], "layers": [{"name": layer, "chunks": []} for layer in ("Ground", "Overlay")],
    }))
    entity = scene.create_entity("Map")
    renderer = TileMapRenderer2D()
    renderer.tilemap_uuid = asset.uuid
    entity.add_component(renderer)
    extension_context.viewport_geometry = SimpleNamespace(
        world_ray_from_viewport_point=lambda x, y: Ray3(Vec3(x, -2, y), Vec3.unit_y()),
    )
    extension = TileMapEditorExtension()
    extension.attach(extension_context, entity, entity.get_tc_component("TileMapRenderer2D"))
    yield asset, extension
    extension.detach()
    assert extension_context.active_viewport_tools == 0


def test_tile_map_painting_routes_strokes_to_selected_layer_and_saves_once(tile_map, extension_context, monkeypatch):
    asset, extension = tile_map
    save = Mock(wraps=tile_map_plugin.persist_tile_descriptor)
    monkeypatch.setattr(tile_map_plugin, "persist_tile_descriptor", save)
    monkeypatch.setattr(tile_map_plugin, "_authored_revisions", {})

    def pointer(phase, x=0.1, y=1.1, button=MouseButton.LEFT.value):
        event = ViewportPointerEvent()
        event.phase = phase
        event.button = button
        event.screen = Vec2f(x, y)
        return extension_context.dispatch_viewport_pointer(event)

    snapshots = []
    extension.set_changed_handler(snapshots.append)
    extension.set_layer(1)
    extension.set_tile("grass")
    extension.set_orientation(True, False, 2)
    extension.set_mode("brush")
    assert extension_context.active_viewport_tools == 1
    assert not pointer("down", button=MouseButton.RIGHT.value)
    assert pointer("down", -2.8, 1.4)
    assert pointer("move", 1.1, 1.4)
    save.assert_not_called()
    assert pointer("up", 2.1, 1.4)
    save.assert_called_once()
    path = Path(asset.source_path)
    painted = json.loads(path.read_text(encoding="utf-8"))
    ground, overlay = painted["layers"]
    assert not ground["chunks"]
    assert sum(len(chunk["cells"]) for chunk in overlay["chunks"]) == 6
    orientation = {"flip_x": True, "flip_y": False, "rotation": 2}
    for x in range(-3, 3):
        assert asset.cell(1, x, 1) == {"tile": "grass", **orientation}

    extension.set_tile("brick")
    extension.set_mode("erase")
    assert pointer("down")
    assert asset.cell(1, 0, 1) is None
    assert pointer("cancel")
    assert json.loads(asset.to_json()) == painted
    save.assert_called_once()

    extension.set_mode("picker")
    assert pointer("down") and pointer("up")
    snapshot = snapshots[-1]
    assert (snapshot.tile, snapshot.rotation, snapshot.mode) == ("grass", 2, "brush")
    extension.set_mode("fill")
    extension.set_tile("brick")
    assert pointer("down") and pointer("up")
    assert save.call_count == 2
    assert asset.load_json(path.read_text(encoding="utf-8"))
    for x in range(-3, 3):
        assert asset.cell(1, x, 1) == {"tile": "brick", **orientation}


def test_native_tile_map_panel_attaches_without_a_selected_asset(document):
    extension = TileMapEditorExtension()
    presentation = project_native_tile_map_extension(extension, document)
    assert presentation.right_panel.stable_id == "editor.inspector.extension.tile-map"
    presentation.refresh()
    controls = {widget.stable_id: widget for row in presentation.right_panel.children for widget in row.children}
    for name in ("layer", "tool", "tile", "source-sprite"):
        assert not controls[f"editor.tile-map.{name}"].enabled
    extension.detach()

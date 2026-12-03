import json
from types import SimpleNamespace

from termin.base import MouseButton
from termin.base._geom_native import Affine3d, Basis3d, Quat, Ray3, Vec3
from termin.editor_core.tile_map_editor_extension import TileMapEditorExtension, cell_under_ray
from termin.editor_native.component_extensions import NativeComponentExtensionContext
from termin.editor_native.tile_map_extension import project_native_tile_map_extension
from termin.gui_native import tc_ui_document_create, tc_ui_document_destroy


def test_tile_map_ray_hits_rotated_scaled_map_with_negative_cells():
    basis = Basis3d.from_quat(Quat.from_axis_angle(Vec3.unit_x(), 0.9)) @ Basis3d.scaling(2.0, 3.0, 4.0)
    pose = Affine3d(basis, Vec3(4.0, 5.0, 6.0))
    origin = pose.transform_point(Vec3(-0.2, -2.0, 1.2))
    direction = pose.transform_vector(Vec3.unit_y()).normalized()
    assert cell_under_ray(Ray3(origin, direction), pose, (0.5, 0.75)) == (-1, 1)
    assert cell_under_ray(Ray3(origin, -direction), pose, (0.5, 0.75)) is None
    assert cell_under_ray(Ray3(origin, Vec3.unit_x()), pose, (0.5, 0.75)) is None


class _TileMap:
    uuid = "map-uuid"
    name = "Map"
    source_path = "Map.tilemap"
    cell_size = (1.0, 1.0)
    layer_names = ("Ground", "Overlay")

    def __init__(self):
        self.cells = {}
        self.fills = []

    def to_json(self):
        return json.dumps([[*position, value] for position, value in self.cells.items()])

    def load_json(self, text):
        self.cells = {(layer, x, y): value for layer, x, y, value in json.loads(text)}
        return True

    def layer_info(self, layer):
        return {"sorting_layer": 0, "order_in_layer": layer, "visible": True}

    def cell(self, layer, x, y):
        return self.cells.get((layer, x, y))

    def set_cell(self, layer, x, y, tile, flip_x=False, flip_y=False, rotation=0):
        key = (layer, x, y)
        if not tile:
            return self.cells.pop(key, None) is not None
        value = {"tile": tile, "flip_x": flip_x, "flip_y": flip_y, "rotation": rotation}
        if self.cells.get(key) == value:
            return False
        self.cells[key] = value
        return True

    def fill(self, *args):
        self.fills.append(args)
        return self.set_cell(*args)


def _pointer(phase, x, y, button=MouseButton.LEFT.value):
    return SimpleNamespace(phase=phase, button=button, screen=SimpleNamespace(x=x, y=y))


def test_tile_map_painting_routes_strokes_to_selected_layer_and_saves_once(monkeypatch):
    asset = _TileMap()
    tileset = SimpleNamespace(tile_ids=("brick", "grass"))
    extension = TileMapEditorExtension()
    monkeypatch.setattr(extension, "_asset", lambda: asset)
    monkeypatch.setattr(extension, "_tileset", lambda _asset: tileset)
    saves = []
    monkeypatch.setattr(extension, "_persist", lambda asset, before: saves.append((before, asset.to_json())) or True)
    view = SimpleNamespace(world_ray_from_viewport_point=lambda x, y: Ray3(Vec3(x, -2, y), Vec3.unit_y()))
    context = NativeComponentExtensionContext(
        document=None, engine=None, request_render=lambda: None, resource_manager=None, viewport_geometry=view,
    )
    entity = SimpleNamespace(valid=lambda: True, transform=SimpleNamespace(global_affine=Affine3d.identity))
    extension.attach(context, entity, None)
    snapshots = []
    extension.set_changed_handler(snapshots.append)
    extension.set_layer(1)
    extension.set_tile("grass")
    extension.set_orientation(True, False, 2)
    extension.set_mode("brush")
    assert context.active_viewport_tools == 1
    assert not context.dispatch_viewport_pointer(_pointer("down", 0, 0, MouseButton.RIGHT.value))
    assert context.dispatch_viewport_pointer(_pointer("down", -2.8, 1.4))
    assert context.dispatch_viewport_pointer(_pointer("move", 1.1, 1.4))
    assert not saves
    assert context.dispatch_viewport_pointer(_pointer("up", 2.1, 1.4))
    assert len(saves) == 1
    assert sorted(asset.cells) == [(1, x, 1) for x in range(-3, 3)]
    assert asset.cell(1, -3, 1) == {"tile": "grass", "flip_x": True, "flip_y": False, "rotation": 2}

    extension.set_tile("brick")
    extension.set_mode("erase")
    assert context.dispatch_viewport_pointer(_pointer("down", 0.1, 1.1))
    assert asset.cell(1, 0, 1) is None
    assert context.dispatch_viewport_pointer(_pointer("cancel", 0.1, 1.1))
    assert asset.cell(1, 0, 1) is not None
    assert len(saves) == 1

    extension.set_mode("picker")
    assert context.dispatch_viewport_pointer(_pointer("down", 0.1, 1.1))
    assert context.dispatch_viewport_pointer(_pointer("up", 0.1, 1.1))
    assert (snapshots[-1].tile, snapshots[-1].rotation, snapshots[-1].mode) == ("grass", 2, "brush")
    extension.set_mode("fill")
    extension.set_tile("brick")
    assert context.dispatch_viewport_pointer(_pointer("down", 0.1, 1.1))
    assert context.dispatch_viewport_pointer(_pointer("up", 0.1, 1.1))
    assert asset.fills == [(1, 0, 1, "brick", True, False, 2)]
    assert len(saves) == 2
    extension.detach()
    assert context.active_viewport_tools == 0


def test_native_tile_map_panel_attaches_without_a_selected_asset(monkeypatch):
    document = tc_ui_document_create()
    extension = TileMapEditorExtension()
    monkeypatch.setattr(extension, "_asset", lambda: None)
    monkeypatch.setattr(extension, "_tileset", lambda _asset: None)
    presentation = project_native_tile_map_extension(extension, document)
    try:
        assert presentation.right_panel.stable_id == "editor.inspector.extension.tile-map"
        assert presentation.right_panel.children
        presentation.refresh()
    finally:
        extension.detach()
        tc_ui_document_destroy(document)

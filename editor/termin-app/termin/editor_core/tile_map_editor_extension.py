"""Map-local viewport painting and persistence for TileMapRenderer2D."""

from __future__ import annotations

from collections.abc import Callable, Iterator
from dataclasses import dataclass
import json
import logging
import math

from termin.base import Action, Key, MouseButton


_logger = logging.getLogger(__name__)
_TOOLS = ("off", "brush", "erase", "fill", "picker")


@dataclass(frozen=True)
class TileMapEditorSnapshot:
    map_name: str
    layers: tuple[str, ...]
    layer: int
    sorting_layer: int
    order_in_layer: int
    layer_visible: bool
    tiles: tuple[str, ...]
    tile: str
    mode: str
    flip_x: bool
    flip_y: bool
    rotation: int
    status: str


def cell_under_ray(ray, local_to_world, cell_size: tuple[float, float]) -> tuple[int, int] | None:
    """Intersect the displayed map in local coordinates, including scaled parents."""
    origin = local_to_world.try_inverse_transform_point(ray.origin)
    direction = local_to_world.try_inverse_transform_vector(ray.direction)
    if origin is None or direction is None:
        _logger.error("Tile map transform cannot be inverted for viewport painting")
        return None
    if abs(direction.y) <= 1e-12 * direction.norm():
        return None
    distance = -origin.y / direction.y
    if distance < 0:
        return None
    x = (origin.x + distance * direction.x) / cell_size[0]
    y = (origin.z + distance * direction.z) / cell_size[1]
    if not (math.isfinite(x) and math.isfinite(y) and -(2**31) <= x < 2**31 and -(2**31) <= y < 2**31):
        return None
    return math.floor(x), math.floor(y)


def cells_along_stroke(start: tuple[int, int], end: tuple[int, int]) -> Iterator[tuple[int, int]]:
    """Rasterize the line between pointer samples so a fast stroke leaves no gaps."""
    x, y = start
    end_x, end_y = end
    dx, dy = abs(end_x - x), -abs(end_y - y)
    step_x, step_y = (1 if x < end_x else -1), (1 if y < end_y else -1)
    error = dx + dy
    while (x, y) != end:
        double_error = 2 * error
        if double_error >= dy:
            error += dy
            x += step_x
        if double_error <= dx:
            error += dx
            y += step_y
        yield x, y


class TileMapEditorExtension:
    def __init__(self) -> None:
        self._editor = None
        self._entity = None
        self._component_ref = None
        self._asset_uuid = ""
        self._layer = 0
        self._tile = ""
        self._mode = "off"
        self._flip_x = self._flip_y = False
        self._rotation = 0
        self._status = ""
        self._changed: Callable[[TileMapEditorSnapshot], None] | None = None
        self._stroke_asset = None
        self._stroke_original: str | None = None
        self._stroke_cell: tuple[int, int] | None = None
        self._stroke_changed = False

    def attach(self, editor, entity, component_ref) -> None:
        self._editor = editor
        self._entity = entity
        self._component_ref = component_ref
        editor.add_viewport_pointer_handler(self._on_pointer)
        editor.add_viewport_key_handler(self._on_key)

    def detach(self) -> None:
        self.set_mode("off")
        if self._editor is not None:
            self._editor.remove_viewport_pointer_handler(self._on_pointer)
            self._editor.remove_viewport_key_handler(self._on_key)
        self._changed = None
        self._editor = self._entity = self._component_ref = None

    def set_changed_handler(self, handler: Callable[[TileMapEditorSnapshot], None]) -> None:
        self._changed = handler
        self.refresh()

    def refresh(self) -> None:
        asset = self._asset()
        uuid = asset.uuid if asset is not None else ""
        if uuid != self._asset_uuid:
            self._finish_stroke(cancel=True)
            self._set_tool("off")
            self._layer = 0
            self._tile = ""
            self._asset_uuid = uuid
            self._status = ""
        layers = tuple(asset.layer_names) if asset is not None else ()
        self._layer = min(self._layer, max(0, len(layers) - 1))
        layer = asset.layer_info(self._layer) if layers else None
        tileset = self._tileset(asset)
        tiles = tuple(tileset.tile_ids) if tileset is not None else ()
        if self._tile not in tiles:
            self._tile = tiles[0] if tiles else ""
        if self._changed is not None:
            self._changed(TileMapEditorSnapshot(
                map_name=asset.name if asset is not None else "",
                layers=layers,
                layer=self._layer,
                sorting_layer=layer["sorting_layer"] if layer is not None else 0,
                order_in_layer=layer["order_in_layer"] if layer is not None else 0,
                layer_visible=layer["visible"] if layer is not None else False,
                tiles=tiles,
                tile=self._tile,
                mode=self._mode,
                flip_x=self._flip_x,
                flip_y=self._flip_y,
                rotation=self._rotation,
                status=self._status,
            ))

    def set_mode(self, mode: str) -> None:
        if mode not in _TOOLS:
            raise ValueError(f"Unknown tile map tool {mode!r}")
        self._finish_stroke(cancel=True)
        self._set_tool(mode)
        self.refresh()

    def set_layer(self, index: int) -> None:
        if index < 0:
            return
        self._finish_stroke(cancel=True)
        self._layer = index
        self.refresh()

    def set_tile(self, tile: str) -> None:
        self._finish_stroke(cancel=True)
        self._tile = tile
        self.refresh()

    def set_orientation(self, flip_x: bool, flip_y: bool, rotation: int) -> None:
        self._finish_stroke(cancel=True)
        self._flip_x, self._flip_y, self._rotation = flip_x, flip_y, rotation
        self.refresh()

    def add_layer(self) -> None:
        asset = self._asset()
        if asset is None:
            return
        self._finish_stroke(cancel=True)
        layers = asset.layer_names
        number = len(layers) + 1
        while f"Layer {number}" in layers:
            number += 1
        original = asset.to_json()
        index = asset.add_layer(f"Layer {number}", 0, number - 1)
        if index >= 0 and self._persist(asset, original):
            self._layer = index
        self.refresh()

    def set_layer_options(self, sorting_layer: int, order_in_layer: int, visible: bool) -> None:
        asset = self._asset()
        if asset is None or self._layer >= len(asset.layer_names):
            return
        self._finish_stroke(cancel=True)
        original = asset.to_json()
        if asset.set_layer(self._layer, asset.layer_names[self._layer], sorting_layer, order_in_layer, visible):
            self._persist(asset, original)
        self.refresh()

    def sprite_choices(self) -> tuple[tuple[str, str], ...]:
        if self._editor is None:
            return ()
        records = self._editor.resource_manager.external_assets.iter_records("sprite_asset")
        return tuple(sorted((record.name, record.uuid) for record in records))

    def add_sprite(self, sprite_name: str, sprite_uuid: str) -> None:
        """Make a reusable tile from an already imported sprite."""
        tileset = self._tileset(self._asset())
        if tileset is None:
            return
        original = tileset.to_json()
        payload = json.loads(original)
        tile_id = sprite_name
        suffix = 2
        while tile_id in tileset.tile_ids:
            tile_id = f"{sprite_name} {suffix}"
            suffix += 1
        payload["tiles"].append({
            "id": tile_id,
            "sprite": {"type": "uuid", "kind": "sprite_asset", "role": "sprite", "uuid": sprite_uuid},
        })
        if tileset.load_json(json.dumps(payload)) and self._persist(tileset, original):
            self._tile = tile_id
        self.refresh()

    def _asset(self):
        from termin.render_components import TcTileMapAsset

        if self._component_ref is None or not self._component_ref.valid:
            return None
        component = self._component_ref.to_python()
        if component is None or not component.tilemap_uuid:
            return None
        asset = TcTileMapAsset.from_uuid(component.tilemap_uuid)
        return asset if asset.is_loaded and asset.source_path else None

    @staticmethod
    def _tileset(asset):
        from termin.render_components import TcTileSetAsset

        if asset is None:
            return None
        tileset = TcTileSetAsset.from_uuid(asset.tileset_uuid)
        return tileset if tileset.is_loaded else None

    def _set_tool(self, mode: str) -> None:
        if self._editor is not None:
            if mode != "off" and self._mode == "off":
                self._editor.begin_viewport_tool()
            elif mode == "off" and self._mode != "off":
                self._editor.end_viewport_tool()
        self._mode = mode

    def _on_key(self, event) -> bool:
        if self._mode == "off" or event.key != Key.ESCAPE.value or event.action != Action.PRESS.value:
            return False
        self.set_mode("off")
        return True

    def _on_pointer(self, event) -> bool:
        if event.phase in ("cancel", "up"):
            active = self._stroke_asset is not None
            if active and event.phase == "up":
                self._move_stroke(event)
            self._finish_stroke(cancel=event.phase == "cancel")
            if active:
                self.refresh()
            return active
        if self._mode == "off" or self._editor is None or self._entity is None or not self._entity.valid():
            return False
        if event.phase == "move":
            if self._stroke_asset is None:
                return False
            self._move_stroke(event)
            return True
        if event.phase != "down" or event.button != MouseButton.LEFT.value:
            return False
        asset = self._asset()
        if asset is None or self._layer >= len(asset.layer_names):
            self.refresh()
            return False
        cell = self._cell(event, asset)
        if cell is None:
            return True
        if self._mode == "picker":
            tile = asset.cell(self._layer, *cell)
            if tile is not None:
                self._tile = tile["tile"]
                self._flip_x = tile["flip_x"]
                self._flip_y = tile["flip_y"]
                self._rotation = tile["rotation"]
                self._set_tool("brush")
                self.refresh()
            return True
        if self._mode in ("brush", "fill") and not self._tile:
            self._status = "Add or select a tile first."
            self.refresh()
            return True
        original = asset.to_json()
        if self._mode == "fill":
            if asset.fill(self._layer, *cell, self._tile, self._flip_x, self._flip_y, self._rotation):
                self._persist(asset, original)
            self.refresh()
            return True
        self._stroke_asset = asset
        self._stroke_original = original
        self._stroke_cell = cell
        self._stroke_changed = self._paint(asset, cell)
        if self._stroke_changed:
            self._editor.request_viewport_update()
        return True

    def _cell(self, event, asset) -> tuple[int, int] | None:
        ray = self._editor.world_ray_from_viewport_point(float(event.screen.x), float(event.screen.y))
        if ray is None:
            return None
        return cell_under_ray(ray, self._entity.transform.global_affine(), asset.cell_size)

    def _move_stroke(self, event) -> None:
        if self._entity is None or not self._entity.valid():
            self._finish_stroke(cancel=True)
            return
        asset = self._stroke_asset
        cell = self._cell(event, asset)
        if cell is None:
            self._stroke_cell = None
            return
        previous = self._stroke_cell
        self._stroke_cell = cell
        if previous is None:
            cells = (cell,)
        elif max(abs(cell[0] - previous[0]), abs(cell[1] - previous[1])) > 4096:
            # A near-parallel ray can jump across a vast part of the unbounded grid.
            cells = (cell,)
        else:
            cells = cells_along_stroke(previous, cell)
        changed = False
        for point in cells:
            changed = self._paint(asset, point) or changed
        if changed:
            self._stroke_changed = True
            self._editor.request_viewport_update()

    def _paint(self, asset, cell: tuple[int, int]) -> bool:
        if self._mode == "erase":
            return asset.set_cell(self._layer, *cell, "")
        return asset.set_cell(self._layer, *cell, self._tile, self._flip_x, self._flip_y, self._rotation)

    def _finish_stroke(self, *, cancel: bool) -> None:
        asset, original, changed = self._stroke_asset, self._stroke_original, self._stroke_changed
        self._stroke_asset = self._stroke_original = self._stroke_cell = None
        self._stroke_changed = False
        if asset is None or not changed:
            return
        if cancel:
            self._restore(asset, original)
        else:
            self._persist(asset, original)
        if self._editor is not None:
            self._editor.request_viewport_update()

    def _persist(self, asset, original: str) -> bool:
        from termin.default_assets.render.tile_map_plugin import persist_tile_descriptor

        try:
            persist_tile_descriptor(asset.source_path, asset.to_json(), authored_uuid=asset.uuid)
        except OSError as exc:
            _logger.exception("Failed to save tile asset %s", asset.source_path)
            self._restore(asset, original)
            self._status = f"Save failed: {exc}"
            return False
        self._status = ""
        self._editor.request_viewport_update()
        return True

    @staticmethod
    def _restore(asset, original: str) -> None:
        if not asset.load_json(original):
            _logger.error("Failed to restore tile asset %s after an interrupted edit", asset.source_path)

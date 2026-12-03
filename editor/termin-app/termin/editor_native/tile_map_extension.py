"""Native inspector controls for tile map painting."""

from __future__ import annotations

from termin.editor_core.component_editor_extension import ComponentExtensionPresentation
from termin.gui_native import TcDocument

from .metrics import EDITOR_UI_METRICS


_TOOLS = ("off", "brush", "erase", "fill", "picker")


def project_native_tile_map_extension(extension, document: TcDocument) -> ComponentExtensionPresentation:
    root = document.create_vstack("native-tile-map-extension")
    root.stable_id = "editor.inspector.extension.tile-map"
    root.set_layout_padding(EDITOR_UI_METRICS.embedded_panel_insets)
    root.set_layout_spacing(EDITOR_UI_METRICS.spacing)
    row_height = EDITOR_UI_METRICS.compact_row
    syncing = False

    def row(label: str):
        layout = document.create_hstack(f"tile-map-{label.lower().replace(' ', '-')}-row")
        layout.set_layout_spacing(EDITOR_UI_METRICS.spacing)
        layout.add_fixed_child(document.create_label(label), 82.0)
        root.add_fixed_child(layout, row_height)
        return layout

    map_name = document.create_status_bar("")
    root.add_fixed_child(map_name.widget, row_height)
    layer = document.create_combo_box()
    layer.widget.stable_id = "editor.tile-map.layer"
    add_layer = document.create_button("+", "tile-map-add-layer")
    layer_row = row("Layer")
    layer_row.add_stretch_child(layer.widget)
    layer_row.add_fixed_child(add_layer.widget, 28.0)
    sort_layer = document.create_spin_box()
    order = document.create_spin_box()
    for name, spin in (("Sort Layer", sort_layer), ("Draw Order", order)):
        spin.set_range(-(2**31), 2**31 - 1)
        spin.step = 1
        spin.decimals = 0
        row(name).add_stretch_child(spin.widget)
    visible = document.create_checkbox(True)
    row("Visible").add_stretch_child(visible.widget)

    tool = document.create_combo_box()
    tool.widget.stable_id = "editor.tile-map.tool"
    for name in _TOOLS:
        tool.add_item(name.title())
    row("Tool").add_stretch_child(tool.widget)
    tile = document.create_combo_box()
    tile.widget.stable_id = "editor.tile-map.tile"
    row("Tile").add_stretch_child(tile.widget)
    flip_x = document.create_checkbox(False)
    flip_y = document.create_checkbox(False)
    row("Flip X").add_stretch_child(flip_x.widget)
    row("Flip Y").add_stretch_child(flip_y.widget)
    rotation = document.create_combo_box()
    for angle in (0, 90, 180, 270):
        rotation.add_item(f"{angle}°")
    row("Rotation").add_stretch_child(rotation.widget)

    sprite = document.create_combo_box()
    sprite.widget.stable_id = "editor.tile-map.source-sprite"
    source_row = row("Sprite")
    source_row.add_stretch_child(sprite.widget)
    add_sprite = document.create_button("Add Tile", "tile-map-add-sprite")
    source_row.add_fixed_child(add_sprite.widget, 82.0)
    status = document.create_status_bar("")
    root.add_fixed_child(status.widget, row_height)

    sprite_choices: tuple[tuple[str, str], ...] = ()

    def choices(combo, names: tuple[str, ...], index: int) -> None:
        if names != tuple(combo.item_text(i) for i in range(combo.item_count)):
            combo.clear()
            for name in names:
                combo.add_item(name)
        combo.selected_index = index

    def sync(snapshot) -> None:
        nonlocal syncing, sprite_choices
        syncing = True
        try:
            map_name.text = snapshot.map_name or "Assign a Tile Map to start painting."
            status.text = snapshot.status or (
                "Edits are saved to the tile map." if snapshot.map_name else ""
            )
            status.widget.visible = bool(status.text)
            choices(layer, snapshot.layers, snapshot.layer if snapshot.layers else -1)
            choices(tile, snapshot.tiles, snapshot.tiles.index(snapshot.tile) if snapshot.tile else -1)
            tool.selected_index = _TOOLS.index(snapshot.mode)
            sort_layer.value = snapshot.sorting_layer
            order.value = snapshot.order_in_layer
            visible.checked = snapshot.layer_visible
            flip_x.checked = snapshot.flip_x
            flip_y.checked = snapshot.flip_y
            rotation.selected_index = snapshot.rotation
            layer.widget.enabled = bool(snapshot.layers)
            add_layer.widget.enabled = bool(snapshot.map_name)
            for widget in (sort_layer, order, visible, tool):
                widget.widget.enabled = bool(snapshot.layers)
            for widget in (tile, rotation, flip_x, flip_y):
                widget.widget.enabled = bool(snapshot.tiles)

            next_sprites = extension.sprite_choices() if snapshot.map_name else ()
            if next_sprites != sprite_choices:
                previous_uuid = (
                    sprite_choices[sprite.selected_index][1]
                    if 0 <= sprite.selected_index < len(sprite_choices)
                    else None
                )
                sprite_choices = next_sprites
                sprite.clear()
                for name, _uuid in sprite_choices:
                    sprite.add_item(name)
                sprite.selected_index = next(
                    (i for i, (_name, uuid) in enumerate(sprite_choices) if uuid == previous_uuid),
                    0 if sprite_choices else -1,
                )
            sprite.widget.enabled = add_sprite.widget.enabled = bool(sprite_choices)
        finally:
            syncing = False

    def update_layer(_value) -> None:
        if not syncing:
            extension.set_layer_options(int(sort_layer.value), int(order.value), visible.checked)

    def update_orientation(_value, _text=None) -> None:
        if not syncing and rotation.selected_index >= 0:
            extension.set_orientation(flip_x.checked, flip_y.checked, rotation.selected_index)

    def choose_tile(index: int, name: str) -> None:
        if not syncing and index >= 0:
            extension.set_tile(name)

    def add_selected_sprite() -> None:
        index = sprite.selected_index
        if 0 <= index < len(sprite_choices):
            extension.add_sprite(*sprite_choices[index])

    layer.connect_changed(lambda index, _: extension.set_layer(index) if not syncing else None)
    tool.connect_changed(lambda index, _: extension.set_mode(_TOOLS[index]) if not syncing and index >= 0 else None)
    tile.connect_changed(choose_tile)
    add_layer.connect_clicked(extension.add_layer)
    sort_layer.connect_changed(update_layer)
    order.connect_changed(update_layer)
    visible.connect_changed(update_layer)
    flip_x.connect_changed(update_orientation)
    flip_y.connect_changed(update_orientation)
    rotation.connect_changed(update_orientation)
    add_sprite.connect_clicked(add_selected_sprite)
    extension.set_changed_handler(sync)
    return ComponentExtensionPresentation(right_panel=root, refresh=extension.refresh)

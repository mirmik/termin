import gc
import weakref
from pathlib import Path

import pytest

from gui_input import key_down, pointer
from termin.gui_native import (
    SrgbColor,
    ColorPickerModel,
    ColorPickerSurfaceKind,
    ColorPickerTextureIds,
    CollectionItem,
    CollectionModel,
    CommandData,
    CommandKind,
    CommandModel,
    DialogAction,
    DialogDismissReason,
    DrawCommandType,
    DrawList,
    EventResult,
    FileDialogFilter,
    FileDialogMode,
    FileDialogModel,
    KeyCode,
    KeyEvent,
    KeyEventType,
    MessageBoxKind,
    MenuBarEntry,
    SelectionMode,
    ModifierFlag,
    PaintContext,
    Point,
    PointerEventType,
    PresentationMetrics,
    Rect,
    Size,
    SceneTransform,
    TableColumn,
    TableColumnModel,
    TableColumnPolicy,
    TableModel,
    TableRowData,
    TreeExpansionModel,
    TreeDropPosition,
    TreeModel,
    TreeTableModel,
    TreeTableRowData,
    ToolBarAlignment,
    ViewportExternalDragEvent,
    ViewportExternalDragPhase,
    ViewportSurfaceHost,
)
from termin.visual_scene import (
    tc_visual_scene_create,
    tc_visual_scene_destroy,
)


def _layout_root(document, widget, width, height):
    assert document.add_root(widget.handle)
    document.layout_roots(Rect(0, 0, width, height))


def _assert_range_selection(widget, erase_first):
    # The binding must pass snapshots that survive a later model mutation.
    changes = []
    widget.selection_mode = SelectionMode.Multiple
    widget.connect_selection_changed(changes.append)
    assert widget.select(2)
    assert widget.select(4, extend=True)
    assert widget.selected_indices == [2, 3, 4]
    erase_first()
    assert widget.selected_indices == [1, 2, 3]
    assert changes == [[2], [2, 3, 4], [1, 2, 3]]


def _assert_selection_error(widget, target):
    def fail(_selection):
        raise LookupError("selection failed")

    widget.connect_selection_changed(fail)
    with pytest.raises(LookupError, match="selection failed"):
        widget.select(target)


def test_list_selection_tracks_model_edits_and_propagates_callback_errors(document):
    model = CollectionModel()
    model.set_items([CollectionItem(str(i), f"Item {i}", "subtitle") for i in range(12)])
    widget = document.create_list_widget(model)
    assert widget.model is model
    assert widget.model.item(7).stable_id == "7"
    widget.set_row_height(32)
    widget.set_row_spacing(2)
    _layout_root(document, widget, 320, 110)

    revision = model.revision
    _assert_range_selection(widget, lambda: model.erase(0))
    assert model.revision == revision + 1
    widget.ensure_visible(10)
    first, end = widget.visible_range
    assert 0 < first <= 10 < end
    _assert_selection_error(widget, 0)


def test_list_click_count_activation_and_model_lifetime(document):
    model = CollectionModel()
    model.append(CollectionItem("item", "Item"))
    widget = document.create_list_widget(model)
    _layout_root(document, widget, 200, 80)
    del model
    gc.collect()
    assert widget.model.item_count == 1

    activations = []
    connection = widget.connect_activated(lambda index, item: activations.append((index, item.stable_id)))
    for count, expected in [(1, []), (2, [(0, "item")]), (3, [(0, "item")])]:
        assert pointer(document, PointerEventType.Down, 10, 10, click_count=count) == EventResult.Handled
        assert activations == expected
    assert widget.disconnect_activated(connection)
    assert not widget.disconnect_activated(connection)
    assert key_down(document, KeyCode.Enter) == EventResult.Handled
    assert activations == [(0, "item")]

    retained_model = widget.model
    assert document.destroy_widget(widget.handle)
    with pytest.raises(RuntimeError, match="stale"):
        _ = widget.selected_indices
    assert retained_model.item_count == 1


def test_file_grid_projects_texture_ids_and_semantic_icons(document):
    model = CollectionModel()
    model.append(CollectionItem("file", "File", ".txt", texture_id=77))
    widget = document.create_file_grid_widget(model)
    assert widget.model is model
    widget.set_icon_size(20)
    _layout_root(document, widget, 120, 100)
    draw_list = DrawList()
    document.paint_roots(PaintContext(draw_list))
    assert [c.texture_id for c in draw_list.commands if c.type == DrawCommandType.Texture] == [77]

    model.update(0, CollectionItem("folder", "Assets", "Folder", icon="folder"))
    draw_list.clear()
    document.paint_roots(PaintContext(draw_list))
    assert not any(c.type == DrawCommandType.Texture for c in draw_list.commands)
    assert sum(c.type == DrawCommandType.FillRoundedRect for c in draw_list.commands) >= 2


def test_file_grid_callbacks_and_model_lifetime(document):
    model = CollectionModel()
    model.set_items([CollectionItem(f"file-{i}", f"File {i}", ".txt", enabled=i != 3) for i in range(20)])
    widget = document.create_file_grid_widget(model)
    widget.set_tile_size(50, 30)
    widget.set_tile_spacing(0)
    widget.set_padding(0)
    _layout_root(document, widget, 120, 90)
    assert (widget.column_count, widget.row_count) == (2, 10)
    assert widget.has_scrollbar and widget.scrollbar_thumb_rect.height > 0

    activated, deleted, contexts, drags = [], [], [], []
    widget.connect_activated(lambda index, item: activated.append((index, item.stable_id)))
    widget.connect_delete_requested(lambda index, item: deleted.append((index, item.stable_id)))
    widget.connect_context_menu_requested(lambda index, x, y: contexts.append((index, x, y)))
    widget.connect_drag_requested(lambda index, x, y, modifiers: drags.append((index, x, y, modifiers)))

    assert pointer(document, PointerEventType.Down, 10, 10) == EventResult.Handled
    assert pointer(document, PointerEventType.Up, 10, 10) == EventResult.Handled
    for key in (KeyCode.Down, KeyCode.Right, KeyCode.Enter, KeyCode.Delete):
        assert key_down(document, key) == EventResult.Handled
    assert activated == deleted == [(4, "file-4")]

    assert pointer(document, PointerEventType.Down, 105, 85, button=1) == EventResult.Handled
    assert contexts == [(-1, 105, 85)]
    assert pointer(document, PointerEventType.Down, 10, 10) == EventResult.Handled
    assert pointer(document, PointerEventType.Move, 160, 140, modifiers=ModifierFlag.Ctrl) == EventResult.Handled
    assert pointer(document, PointerEventType.Up, 160, 140, modifiers=ModifierFlag.Ctrl) == EventResult.Handled
    assert drags == [(0, 160, 140, int(ModifierFlag.Ctrl))]

    del model
    gc.collect()
    assert widget.model.item_count == 20
    _assert_selection_error(widget, 1)


def test_toolbar_command_data_and_activation(document):
    model = CommandModel()
    save = model.append(CommandData("save", "Save", shortcut="Ctrl+S", tooltip="Save scene"))
    model.append(CommandData("separator", kind=CommandKind.Separator))
    snap = model.append(CommandData("snap", "Snap", checkable=True))
    toolbar = document.create_tool_bar(model)
    assert toolbar.model is model
    toolbar.alignment = ToolBarAlignment.End
    _layout_root(document, toolbar, 360, 40)
    assert toolbar.alignment == ToolBarAlignment.End
    assert len(toolbar.item_rects) == 3
    assert CommandData("refresh-icon", icon_id="refresh", tooltip="Refresh").icon_id == "refresh"
    with pytest.raises(ValueError, match="icon id is not registered"):
        model.append(CommandData("unknown-icon", icon_id="missing"))

    activations = []
    toolbar.connect_activated(
        lambda index, command_id, command: activations.append((index, command_id, command.stable_id, command.checked))
    )
    assert pointer(document, PointerEventType.Move, toolbar.item_rects[0].x + 2, 20) == EventResult.Handled
    assert toolbar.hovered_tooltip == "Save scene"
    x = toolbar.item_rects[2].x + 2
    assert pointer(document, PointerEventType.Down, x, 20) == EventResult.Handled
    assert pointer(document, PointerEventType.Up, x, 20) == EventResult.Handled
    assert activations == [(2, snap, "snap", True)]
    assert model.command(snap).data.checked
    model.set_enabled(save, False)
    assert not model.command(save).data.enabled


def test_status_message_shadows_updated_text_until_cleared(document):
    status = document.create_status_bar("Ready")
    assert status.displayed_text == "Ready"
    status.show_message("Saved ✓")
    status.text = "Idle"
    assert status.has_message
    assert status.displayed_text == "Saved ✓"
    status.clear_message()
    assert status.displayed_text == "Idle"


def test_toolbar_retains_model_and_propagates_activation_errors(document):
    model = CommandModel()
    model.append(CommandData("run", "Run"))
    toolbar = document.create_tool_bar(model)
    _layout_root(document, toolbar, 200, 40)
    del model
    gc.collect()
    assert toolbar.model.command_count == 1

    def fail_activation(_index, _command_id, _command):
        raise RuntimeError("toolbar activation failed")

    toolbar.connect_activated(fail_activation)
    x = toolbar.item_rects[0].x + 2
    assert pointer(document, PointerEventType.Down, x, 20) == EventResult.Handled
    with pytest.raises(RuntimeError, match="toolbar activation failed"):
        pointer(document, PointerEventType.Up, x, 20)


def test_submenu_and_menu_bar_shortcuts_deliver_command_ids(document):
    submenu = CommandModel()
    recent = submenu.append(CommandData("recent-scene", "Scene.termin"))
    model = CommandModel()
    model.append(CommandData("disabled", "Disabled", enabled=False))
    model.append(CommandData("recent", "Recent", submenu=submenu))
    save = model.append(CommandData("save", "Save", shortcut="Ctrl+S", checkable=True))
    profiler = model.append(CommandData("profiler", "Profiler", shortcut="F7", checkable=True))
    menu = document.create_menu(model)
    menu.max_visible_height = 64
    activations = []
    menu.connect_activated(
        lambda index, command_id, command: activations.append((index, command_id, command.stable_id))
    )
    assert menu.show(Point(390, 290), Rect(0, 0, 400, 300))
    for key in (KeyCode.Down, KeyCode.Right, KeyCode.Enter):
        assert key_down(document, key) == EventResult.Handled
    assert activations == [(0, recent, "recent-scene")]
    assert document.overlay_count == 0

    bar = document.create_menu_bar()
    bar.entries = [MenuBarEntry("file", "File", model)]
    _layout_root(document, bar, 400, 30)
    shortcuts = []
    bar.connect_activated(
        lambda index, command_id, command: shortcuts.append((index, command_id, command.stable_id, command.checked))
    )
    assert bar.dispatch_shortcut(ord("s"), int(ModifierFlag.Ctrl))
    assert bar.dispatch_shortcut(KeyCode.F7.value, 0)
    grow = model.append(CommandData("grow-brush", "Grow brush", shortcut="Ctrl+]"))
    assert bar.dispatch_shortcut(ord("]"), int(ModifierFlag.Ctrl))
    assert shortcuts == [(0, save, "save", True), (0, profiler, "profiler", True), (0, grow, "grow-brush", False)]


def test_dialog_results_and_unused_actions(document, capfd):
    bounds = Rect(0, 0, 640, 480)
    dialog = document.create_dialog("Confirm")
    dialog.actions = [
        DialogAction("apply", "Apply", is_default=True),
        DialogAction("cancel", "Cancel", is_cancel=True),
    ]
    results = []
    dialog.connect_finished(lambda result: results.append((result.action_id, result.reason)))
    assert dialog.show(bounds)
    assert key_down(document, KeyCode.Escape) == EventResult.Handled
    assert results == [("cancel", DialogDismissReason.Escape)]
    assert not dialog.open
    assert document.destroy_widget_recursive(dialog.handle)
    assert "stale widget handle" not in capfd.readouterr().err

    progress = document.create_dialog("Loading")
    progress.actions = []
    progress.dismiss_on_escape = False
    assert progress.show(bounds)
    assert key_down(document, KeyCode.Escape) == EventResult.Handled
    assert progress.open
    assert progress.close()


def test_message_and_input_dialog_results(document):
    bounds = Rect(0, 0, 640, 480)
    message = document.create_message_box("Delete", "Delete selected entity?", MessageBoxKind.Question)
    results = []
    message.connect_finished(lambda result: results.append(result.action_id))
    assert message.show(bounds)
    assert key_down(document, KeyCode.Escape) == EventResult.Handled
    assert results == ["no"]

    dialog = document.create_input_dialog("Rename", "New name", "Old name")
    values = []
    dialog.connect_value_finished(values.append)
    assert dialog.show(bounds)
    dialog.value = "New name"
    assert key_down(document, KeyCode.Enter) == EventResult.Handled
    assert dialog.show(bounds)
    assert key_down(document, KeyCode.Escape) == EventResult.Handled
    assert values == ["New name", None]


@pytest.mark.parametrize("mode", [FileDialogMode.OpenFile, FileDialogMode.OpenDirectory])
def test_open_dialog_drops_handles_for_unused_rows(document, mode, tmp_path: Path, capfd):
    document.presentation_metrics = PresentationMetrics.identity(Size(1024, 768))
    dialog = document.create_file_dialog(mode)
    dialog.set_initial_directory(str(tmp_path))
    assert dialog.show(Rect(0, 0, 1024, 768))
    dialog.set_file_name("Candidate.scene")
    assert dialog.model.file_name == "Candidate.scene"
    assert dialog.activate("cancel")
    assert "stale widget handle" not in capfd.readouterr().err


def test_file_dialog_converts_filters_and_selected_paths(document, tmp_path: Path):
    (tmp_path / "folder").mkdir()
    text_file = tmp_path / "readme.TXT"
    text_file.write_text("hello", encoding="utf-8")
    (tmp_path / "image.png").write_bytes(b"png")

    filters = FileDialogModel.parse_filter_string("Text | *.txt;;Images | *.png")
    assert [(item.label, item.patterns) for item in filters] == [("Text", ["*.txt"]), ("Images", ["*.png"])]
    save = FileDialogModel(FileDialogMode.SaveFile)
    save.set_filters(filters)
    assert save.navigate(str(tmp_path))
    save.file_name = "scene.txt"
    assert save.confirm().path == str(tmp_path / "scene.txt")

    dialog = document.create_file_dialog(FileDialogMode.OpenFile)
    dialog.title = "Choose text"
    assert dialog.title == "Choose text"
    dialog.set_initial_directory(str(tmp_path))
    dialog.set_filters([FileDialogFilter("Text", ["*.txt"])])
    results = []
    dialog.connect_path_finished(results.append)
    assert dialog.show(Rect(0, 0, 800, 600))
    assert not dialog.activate("accept")
    assert dialog.open
    assert [entry.name for entry in dialog.model.entries] == ["folder", "readme.TXT"]
    assert dialog.model.select(1)
    assert dialog.activate("accept")
    assert results == [str(text_file)]


def test_color_picker_projects_surface_data_and_invalidations(document):
    model = ColorPickerModel(SrgbColor(1., 0., 0., 0.5), show_alpha=True)
    model.hex = "#808080"
    assert model.hex == "#808080"
    assert isinstance(model.srgb_color, SrgbColor)
    assert tuple(model.srgb_color) == pytest.approx((128. / 255.,) * 3 + (1.,))

    picker = document.create_color_picker(model)
    assert picker.model is model
    surface = picker.surface(ColorPickerSurfaceKind.SaturationValue)
    assert (surface.width, surface.height, len(surface.rgba)) == (64, 64, 64 * 64 * 4)
    invalidated = []
    picker.connect_surfaces_invalidated(invalidated.append)
    model.hue = 0.25
    assert invalidated
    assert picker.surface(ColorPickerSurfaceKind.SaturationValue).revision == model.revision

    picker.texture_ids = ColorPickerTextureIds(11, 12, 13)
    _layout_root(document, picker, 250, 244)
    commands = DrawList()
    document.paint_roots(PaintContext(commands))
    assert sorted(c.texture_id for c in commands.commands if c.type == DrawCommandType.Texture) == [11, 12, 13]


def test_color_dialog_returns_typed_colors_or_none(document):
    dialog = document.create_color_dialog(SrgbColor(1., 0., 0., 0.5), show_alpha=True)
    results, typed_results = [], []
    dialog.connect_color_finished(results.append)
    dialog.connect_srgb_color_finished(typed_results.append)
    bounds = Rect(0, 0, 640, 480)
    assert dialog.show(bounds)
    dialog.color = SrgbColor(0., 0.5, 1., 0.25)
    assert dialog.activate("ok")
    assert (results[0].g, results[0].a) == pytest.approx((0.5, 0.25))
    assert isinstance(typed_results[0], SrgbColor)
    assert tuple(typed_results[0]) == pytest.approx((0., 0.5, 1., 0.25))
    assert dialog.show(bounds)
    assert dialog.activate("cancel")
    assert results[1] is None
    assert typed_results[1] is None


def test_tree_projects_expanded_rows_and_rejects_cycles(document):
    model = TreeModel()
    root = model.append_root(CollectionItem("root", "Root"))
    other = model.append_root(CollectionItem("other", "Other"))
    for i in range(10):
        model.append_child(root, CollectionItem(str(i), f"Child {i}"))
    expansion = TreeExpansionModel()
    expansion.set_expanded(root, True)
    widget = document.create_tree_widget(model, expansion)
    assert widget.model is model
    assert widget.expansion_model is expansion
    widget.set_row_height(24)
    widget.set_row_spacing(1)
    _layout_root(document, widget, 320, 100)

    assert model.node_count == widget.visible_count == 12
    assert widget.visible_row(0).node == root
    assert widget.visible_row(1).depth == 1
    child = model.children(root)[-1]
    assert widget.select(child)
    assert widget.selected_node == child
    assert widget.visible_range[0] > 0
    model.move(child, other)
    assert model.node(child).parent == other
    with pytest.raises(ValueError, match="cycle"):
        model.move(other, child)


def test_tree_callbacks_use_node_ids_and_clear_selection_on_erase(document):
    model = TreeModel()
    root = model.append_root(CollectionItem("root", "Root"))
    first = model.append_child(root, CollectionItem("first", "First"))
    model.append_child(root, CollectionItem("disabled", "Disabled", enabled=False))
    last = model.append_child(root, CollectionItem("last", "Last"))
    widget = document.create_tree_widget(model)
    widget.set_row_height(30)
    _layout_root(document, widget, 220, 90)

    expansions, selections, activated, deleted, contexts = [], [], [], [], []
    widget.connect_expansion_changed(lambda node, value: expansions.append((node, value)))
    widget.connect_selection_changed(selections.append)
    widget.connect_activated(lambda node, item: activated.append((node, item.stable_id)))
    widget.connect_delete_requested(lambda node, item: deleted.append((node, item.stable_id)))
    widget.connect_context_menu_requested(lambda node, x, y: contexts.append((node, x, y)))

    assert pointer(document, PointerEventType.Down, 5, 15) == EventResult.Handled
    assert expansions == [(root, True)]
    assert pointer(document, PointerEventType.Down, 40, 15) == EventResult.Handled
    assert pointer(document, PointerEventType.Down, 40, 15, button=1) == EventResult.Handled
    assert contexts == [(root, 40, 15)]
    for key in (KeyCode.Down, KeyCode.Down, KeyCode.Enter, KeyCode.Delete):
        assert key_down(document, key) == EventResult.Handled
    assert activated == deleted == [(last, "last")]
    model.erase(last)
    assert widget.selected_node == selections[-1] == 0
    _assert_selection_error(widget, first)


def test_tree_row_toggle_signal_identifies_the_selected_control(document):
    model = TreeModel()
    node = model.append_root(CollectionItem(
        "layer", "Layer", primary_toggle=True, primary_checked=True, primary_toggle_label="Visible",
        secondary_toggle=True, secondary_checked=False, secondary_toggle_label="Solo",
    ))
    widget = document.create_tree_widget(model)
    widget.set_row_height(30)
    _layout_root(document, widget, 220, 60)
    item = model.node(node).item
    assert item.primary_checked and not item.secondary_checked
    assert (item.primary_toggle_label, item.secondary_toggle_label) == ("Visible", "Solo")

    toggles = []
    widget.connect_toggle_activated(lambda selected, index, current: toggles.append((selected, index, current.stable_id)))
    assert pointer(document, PointerEventType.Down, 22, 15) == EventResult.Handled
    assert pointer(document, PointerEventType.Up, 22, 15) == EventResult.Handled
    assert widget.selected_node == 0
    assert widget.select(node)
    assert key_down(document, KeyCode.Space, modifiers=ModifierFlag.Shift) == EventResult.Handled
    model.update(node, CollectionItem("layer", "Layer", enabled=False, primary_toggle=True))
    assert pointer(document, PointerEventType.Down, 22, 15) == EventResult.Ignored
    assert toggles == [(node, 0, "layer"), (node, 1, "layer")]


def test_tree_drag_drop_signal_reports_position(document):
    model = TreeModel()
    first = model.append_root(CollectionItem("first", "First"))
    second = model.append_root(CollectionItem("second", "Second"))
    widget = document.create_tree_widget(model)
    widget.draggable = True
    widget.set_row_height(30)
    _layout_root(document, widget, 220, 90)
    drops = []
    widget.connect_drop_requested(lambda dragged, target, position: drops.append((dragged, target, position)))
    assert pointer(document, PointerEventType.Down, 40, 15) == EventResult.Handled
    assert pointer(document, PointerEventType.Move, 40, 45) == EventResult.Handled
    assert widget.dragging
    assert pointer(document, PointerEventType.Up, 40, 45) == EventResult.Handled
    assert drops == [(first, second, TreeDropPosition.Inside)]


def test_tree_table_maps_ids_with_slashes_and_preserves_selection(document):
    model = TreeTableModel()

    def update_rows(child_time):
        model.set_rows([
            TreeTableRowData("root", "", ["Root", "12.0"]),
            TreeTableRowData("child/with/slash", "root", ["Child/With/Slash", child_time]),
            TreeTableRowData("other", "", ["Other", "2.0"]),
        ])

    update_rows("8.0")
    root, child = model.find("root"), model.find("child/with/slash")
    assert model.node(root).children == [child]

    columns = TableColumnModel()
    columns.set_columns([
        TableColumn("section", "Section", min_width=120),
        TableColumn("ms", "ms", TableColumnPolicy.Fixed, width=60),
    ])
    expansion = TreeExpansionModel()
    expansion.set_expanded(root, True)
    widget = document.create_tree_table_widget(model, columns, expansion)
    _layout_root(document, widget, 320, 150)
    assert widget.visible_count == 3
    assert widget.visible_row(1).depth == 1
    assert widget.column_layout[1].width == pytest.approx(60)
    assert widget.select(child)
    update_rows("7.0")
    assert model.find("child/with/slash") == widget.selected_node == child
    assert widget.expanded(root)
    widget.set_expanded(root, False)
    assert widget.visible_count == 2


def test_table_converts_columns_and_tracks_selected_indices_after_erase(document):
    model = TableModel()
    model.set_rows([TableRowData(str(i), [f"Row {i}", str(i), "Ready"]) for i in range(12)])
    columns = TableColumnModel()
    columns.set_columns([
        TableColumn("name", "Name", TableColumnPolicy.Fixed, width=80, min_width=60),
        TableColumn("value", "Value", min_width=40),
        TableColumn("state", "State", min_width=40, max_width=160, stretch=2),
    ])
    widget = document.create_table_widget(model, columns)
    assert widget.model is model
    assert widget.column_model is columns
    widget.set_row_height(24)
    widget.set_header_height(28)
    _layout_root(document, widget, 400, 128)
    assert [c.width for c in widget.column_layout] == pytest.approx([80, 160, 160])
    _assert_range_selection(widget, lambda: model.erase(model.row_at(0).id))
    widget.ensure_visible(10)
    first, end = widget.visible_range
    assert 0 < first <= 10 < end


def test_table_callbacks_resize_and_model_lifetime(document):
    model = TableModel()
    first = model.append(TableRowData("first", ["First", "1"]))
    model.append(TableRowData("disabled", ["Disabled", "2"], enabled=False))
    last = model.append(TableRowData("last", ["Last", "3"]))
    columns = TableColumnModel()
    columns.set_columns([
        TableColumn("name", "Name", TableColumnPolicy.Fixed, width=100, min_width=60, max_width=180),
        TableColumn("value", "Value"),
    ])
    widget = document.create_table_widget(model, columns)
    widget.set_row_height(30)
    widget.set_header_height(30)
    _layout_root(document, widget, 260, 120)

    headers, resized, activated, contexts = [], [], [], []
    header = widget.connect_header_clicked(lambda index, column: headers.append((index, column.stable_id)))
    resize = widget.connect_column_resized(lambda index, width: resized.append((index, width)))
    activation = widget.connect_activated(lambda index, row, data: activated.append((index, row, data.stable_id)))
    context = widget.connect_context_menu_requested(lambda index, x, y: contexts.append((index, x, y)))

    assert pointer(document, PointerEventType.Down, 20, 15) == EventResult.Handled
    assert headers == [(0, "name")]
    assert pointer(document, PointerEventType.Down, 20, 45) == EventResult.Handled
    assert key_down(document, KeyCode.Down) == EventResult.Handled
    assert key_down(document, KeyCode.Enter) == EventResult.Handled
    assert activated == [(2, last, "last")]
    assert pointer(document, PointerEventType.Down, 20, 45, button=1) == EventResult.Handled
    assert contexts == [(0, 20, 45)]

    assert pointer(document, PointerEventType.Down, 100, 15) == EventResult.Handled
    assert pointer(document, PointerEventType.Move, 140, -50) == EventResult.Handled
    assert pointer(document, PointerEventType.Up, 140, -50) == EventResult.Handled
    assert resized[-1] == pytest.approx((0, 140))
    assert widget.disconnect_header_clicked(header)
    assert widget.disconnect_column_resized(resize)
    assert widget.disconnect_activated(activation)
    assert widget.disconnect_context_menu_requested(context)

    model.insert(0, TableRowData("inserted", ["Inserted", "0"]))
    assert model.index_of(first) == 1
    del model, columns
    gc.collect()
    assert widget.model.row_count == 4
    assert widget.column_model.column_count == 2
    _assert_selection_error(widget, 0)


class _SurfaceHost:
    def __init__(self, *, valid=True):
        self.valid = valid
        self.size = (64, 64)
        self.calls = []

    def is_valid(self):
        return self.valid

    def get_tgfx_color_tex_id(self):
        assert self.valid
        return 91

    def framebuffer_size(self):
        assert self.valid
        return self.size

    def resize(self, width, height):
        self.calls.append(("resize", width, height))
        self.size = (width, height)
        return True

    def dispatch_pointer_move(self, x, y):
        self.calls.append(("move", x, y))
        return True

    def dispatch_pointer_button(self, x, y, button, action, modifiers, click_count):
        self.calls.append(("button", x, y, button, action, modifiers, click_count))
        return True

    def dispatch_wheel(self, x, y, wheel_x, wheel_y, modifiers):
        self.calls.append(("wheel", x, y, wheel_x, wheel_y, modifiers))
        return True

    def dispatch_key(self, key, scancode, action, modifiers):
        self.calls.append(("key", key, scancode, action, modifiers))
        return True

    def dispatch_text(self, codepoint):
        self.calls.append(("text", codepoint))
        return True


def test_viewport_forwards_input_to_python_surface_and_releases_it_on_detach(document):
    viewport = document.create_viewport3d()
    assert document.add_root(viewport.handle)
    surface = _SurfaceHost()
    assert isinstance(surface, ViewportSurfaceHost)
    weak_surface = weakref.ref(surface)
    ordering = []
    viewport.connect_before_resize(
        lambda old, new: ordering.append((old.width, old.height, new.width, new.height))
    )
    document.layout_roots(Rect(10.2, 20.3, 300.8, 180.9))
    viewport.set_surface_host(surface)
    assert ordering == [(64, 64, 301, 181)]
    assert surface.calls == [("resize", 301, 181)]
    assert viewport.has_surface and viewport.surface_valid
    assert viewport.surface_size.width == 301

    draw_list = DrawList()
    document.paint_roots(PaintContext(draw_list))
    texture, = [c for c in draw_list.commands if c.type == DrawCommandType.Texture]
    assert texture.texture_id == 91
    assert (texture.rect.x, texture.rect.y, texture.rect.width, texture.rect.height) == (10, 20, 301, 181)

    assert pointer(document, PointerEventType.Down, 42, 65, button=1, click_count=2, modifiers=7) == EventResult.Handled
    assert surface.calls[-2:] == [("move", 32, 45), ("button", 32, 45, 1, 1, 7, 2)]
    key = KeyEvent()
    key.type = KeyEventType.Down
    key.key = KeyCode.A
    key.scancode = 9
    key.modifiers = 3
    key.repeat = True
    assert document.dispatch_key_event(key) == EventResult.Handled
    assert surface.calls[-1] == ("key", 65, 9, 2, 3)
    assert document.dispatch_text_event("AЖ") == EventResult.Handled
    assert surface.calls[-2:] == [("text", ord("A")), ("text", ord("Ж"))]

    drops = []
    viewport.set_external_drag_handler(lambda event: drops.append(event.payload) or True)
    drag = ViewportExternalDragEvent(ViewportExternalDragPhase.Drop, "text/uri-list", "file:///tmp/scene.tscene", 12, 14)
    assert viewport.dispatch_external_drag(drag)
    viewport.set_external_drag_handler(None)
    assert not viewport.dispatch_external_drag(drag)
    assert drops == ["file:///tmp/scene.tscene"]

    del surface
    gc.collect()
    assert weak_surface() is not None
    viewport.detach_surface()
    gc.collect()
    assert weak_surface() is None
    assert not viewport.has_surface


def test_viewport_skips_stale_surface_and_releases_it_on_destroy(document):
    viewport = document.create_viewport3d()
    assert document.add_root(viewport.handle)
    surface = _SurfaceHost(valid=False)
    weak_surface = weakref.ref(surface)
    viewport.set_surface_host(surface)
    del surface
    gc.collect()
    assert weak_surface() is not None
    assert not viewport.surface_valid
    assert viewport.texture_id == 0
    document.layout_roots(Rect(0, 0, 200, 100))
    assert weak_surface().calls == []
    assert document.destroy_widget(viewport.handle)
    gc.collect()
    assert weak_surface() is None


@pytest.fixture
def visual_scene():
    scene = tc_visual_scene_create()
    try:
        yield scene
    finally:
        tc_visual_scene_destroy(scene)


def test_scene_view_forwards_world_coordinates_and_embeds_widgets(document, visual_scene):
    item = visual_scene.create_rect((0, 0, 120, 70), SrgbColor(0.8, 0.2, 0.1, 1.))
    item.position = (10., 20.)
    assert visual_scene.hit_test(20., 30.) == item
    edge = visual_scene.create_polyline([(0., 0.), (200., 0.)], SrgbColor(0.6, 0.7, 0.9, 1.), 10.)
    edge.z_order = -10
    assert visual_scene.hit_test(50., 2.) == edge
    view = document.create_scene_view(visual_scene)
    assert document.add_root(view.handle)
    bounds = Rect(100, 50, 400, 300)
    document.layout_roots(bounds)
    forwarded = []

    def on_pointer(world, event):
        if event.type != PointerEventType.Down:
            return False
        forwarded.append((world.x, world.y))
        return True

    view.set_pointer_handler(on_pointer)
    assert pointer(document, PointerEventType.Down, 120, 80) == EventResult.Handled
    assert pointer(document, PointerEventType.Up, 120, 80) == EventResult.Handled
    assert forwarded == [(20, 30)]
    view.set_pointer_handler(None)
    view.set_key_handler(None)
    view.set_text_handler(None)

    draw_list = DrawList()
    document.paint_roots(PaintContext(draw_list))
    assert any(c.type == DrawCommandType.Canvas2DList for c in draw_list.commands)

    embedded = document.create_button("Embedded")
    assert view.set_widget_portal(item.handle, embedded.handle)
    document.layout_roots(bounds)
    screen = view.world_to_screen(Point(*item.position))
    assert (screen.x, screen.y) == pytest.approx((110, 70))
    view.set_zoom(2., screen)
    world = view.screen_to_world(screen)
    assert (world.x, world.y) == pytest.approx(item.position)
    assert document.hit_test(screen.x + 2, screen.y + 2) == embedded.handle
    assert visual_scene.destroy(item)
    document.layout_roots(bounds)
    assert embedded.widget.parent is None


def test_scene_transform_and_scene_view_handler_errors_propagate(document):
    transform = SceneTransform(10, 20, 2)
    screen = transform.world_to_screen(Point(3, 4))
    assert (screen.x, screen.y) == pytest.approx((16, 28))
    world = transform.screen_to_world(screen)
    assert (world.x, world.y) == pytest.approx((3, 4))

    view = document.create_scene_view()
    _layout_root(document, view, 100, 100)

    def fail_pointer(_world, _event):
        raise RuntimeError("scene pointer failed")

    view.set_pointer_handler(fail_pointer)
    with pytest.raises(RuntimeError, match="scene pointer failed"):
        pointer(document, PointerEventType.Down, 10, 10)


def test_scene_view3d_projects_camera_and_switches_from_target_capture_to_action(document):
    from termin.geombase import Mat44, Vec3
    from termin.gui_native import SceneView3DCamera
    from termin.visual_scene import TargetPointerEventKind3D, tc_visual_scene3d_create, tc_visual_scene3d_destroy

    scene = tc_visual_scene3d_create()
    other_scene = tc_visual_scene3d_create()
    try:
        vertices = ((-0.7, -0.7, 0.5), (0.7, -0.7, 0.5), (0., 0.7, 0.5))
        item = scene.create_primitive(
            vertices, ((0, 1, 2),), colors=(SrgbColor(1., 0.2, 0.1, 1.),) * 3, triangle_parts=(23,),
        )
        view = document.create_scene_view3d(scene)
        view.camera = SceneView3DCamera(Mat44.identity(), Mat44.identity(), Vec3(0., 0., 0.))
        _layout_root(document, view, 100, 100)
        ray = view.world_ray(50, 50)
        assert ray is not None
        assert (ray.origin.x, ray.origin.y, ray.origin.z) == pytest.approx((0, 0, 0))
        assert (ray.direction.x, ray.direction.y, ray.direction.z) == pytest.approx((0, 0, 1))

        target_events, fallbacks = [], []
        view.set_target_pointer_handler(
            item.handle, lambda event: target_events.append((event.kind, event.part, event.captured))
        )
        view.set_fallback_pointer_handler(lambda event, ray: fallbacks.append((event.type, ray is not None)) or True)
        assert pointer(document, PointerEventType.Down, 50, 50) == EventResult.Handled
        assert pointer(document, PointerEventType.Move, 95, 95) == EventResult.Handled
        assert pointer(document, PointerEventType.Up, 95, 95) == EventResult.Handled
        for kind in (TargetPointerEventKind3D.Down, TargetPointerEventKind3D.Move, TargetPointerEventKind3D.Up):
            assert (kind, 23, True) in target_events
        assert all(kind == PointerEventType.Enter for kind, _ in fallbacks)
        assert pointer(document, PointerEventType.Move, 95, 95) == EventResult.Handled
        assert fallbacks[-1] == (PointerEventType.Move, True)

        view.set_target_pointer_handler(item.handle, None)
        actions = []
        view.set_action_handler(item.handle, lambda part, action: actions.append((part, action)))
        assert pointer(document, PointerEventType.Down, 50, 50) == EventResult.Handled
        assert pointer(document, PointerEventType.Up, 50, 50) == EventResult.Handled
        assert actions == [(23, "activate")]

        other_item = other_scene.create_primitive(vertices, ((0, 1, 2),))
        with pytest.raises(ValueError, match="must belong"):
            view.set_target_pointer_handler(other_item.handle, lambda _event: None)
        view.set_action_handler(item.handle, None)
        view.detach_scene()
        assert not view.scene.valid
    finally:
        tc_visual_scene3d_destroy(other_scene)
        tc_visual_scene3d_destroy(scene)

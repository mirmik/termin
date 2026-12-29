from unittest.mock import Mock

from termin.editor_core.registry_viewer_model import (
    RegistryCatalogController,
    RegistryCollectionController,
    RegistryColumn,
    RegistryPage,
    RegistryRow,
)
from termin.editor_native.registry_viewer import (
    build_native_registry_catalog_viewer,
    build_native_registry_viewer,
    connect_registry_viewer_command,
)
from termin.editor_native.shell import build_native_editor_shell
from termin.gui_native import DrawCommandType, DrawList, KeyCode, PaintContext, Rect


class _Types:
    def __init__(self, count):
        self.count = count

    def load_rows(self):
        for index in range(self.count):
            yield RegistryRow(
                f"type.{index:05d}", (f"Type {index}", "Python", "Component", "2/4"),
                f"Details {index}",
            )


class _Scenes:
    def load_rows(self):
        return [
            RegistryRow("leaf", ("Leaf", "1 component"), "needle", parent_id="child"),
            RegistryRow("root", ("Scene", "2 entities"), "scene details"),
            RegistryRow("child", ("Parent", "1 child"), "parent details", parent_id="root"),
        ]


def _open_from_debug_menu(shell, command_id, viewer):
    connect_registry_viewer_command(shell.menu_bar, command_id, viewer)
    # The registry commands have no default shortcut. Dispatch through the real menu bar.
    command = shell.debug_menu_model.command(command_id).data
    command.shortcut = "F12"
    shell.debug_menu_model.update(command_id, command)
    assert not viewer.dialog.open
    assert shell.menu_bar.dispatch_shortcut(KeyCode.F12.value, 0)
    assert viewer.dialog.open
    viewer.document.layout_roots(viewer.viewport())


def test_registry_virtualizes_rows_and_copies_the_filtered_context_row(text_document):
    shell = build_native_editor_shell(text_document)
    clipboard, render = [], Mock()
    viewer = build_native_registry_viewer(
        text_document, RegistryCollectionController(_Types(10_000), copy_text=clipboard.append),
        viewport=lambda: Rect(0, 0, 1280, 720), request_render=render,
    )
    _open_from_debug_menu(shell, shell.inspect_registry_command, viewer)
    assert viewer.table_model.row_count == 10_000
    assert "10000" in viewer.status_bar.text
    first, end = viewer.table_widget.visible_range
    assert first == 0 < end < 30

    render.reset_mock()
    viewer.filter_input.text = "type.0999"
    assert viewer.table_model.row_count == 10
    assert viewer.table_widget.select(0)
    assert viewer.details_model.text == "Details 9990"
    render.assert_called()
    draw_list = DrawList()
    text_document.paint(PaintContext(draw_list))
    assert "Type 9990" in [cmd.text for cmd in draw_list.commands if cmd.type == DrawCommandType.Text]

    assert viewer.show_context_menu(9, 80, 100)
    assert viewer.context_menu.open
    assert viewer.context_model.command_count == 3
    viewer.execute_context_action("copy-name")
    assert clipboard == ["type.09999"]


def test_registry_catalog_switches_table_and_tree_preserving_page_filters(text_document):
    shell = build_native_editor_shell(text_document)
    name = RegistryColumn("name", "Name")
    controller = RegistryCatalogController((
        RegistryPage("types", "Types", (name,), _Types(2)),
        RegistryPage("scenes", "Scenes", (name, RegistryColumn("summary", "Summary")),
                     _Scenes(), hierarchical=True),
    ))
    viewer = build_native_registry_catalog_viewer(
        text_document, controller, title="Core Registry",
        viewport=lambda: Rect(0, 0, 900, 600), request_render=lambda: None,
    )
    _open_from_debug_menu(shell, shell.core_registry_command, viewer)
    assert viewer.table_model.row_count == 2
    viewer.filter_input.text = "type.00001"
    assert viewer.table_model.row_count == 1

    viewer.page_selector.selected_index = 1
    assert controller.current_page.stable_id == "scenes"
    assert viewer.column_model.column_count == 2
    assert viewer.filter_input.text == ""
    assert viewer.tree_root.visible and not viewer.table_root.visible
    assert viewer.tree_model.node_count == 3
    assert viewer.tree_widget.visible_count == 2
    viewer.filter_input.text = "needle"
    assert viewer.tree_widget.visible_count == 3
    leaf = viewer.tree_widget.visible_row(2).node
    assert viewer.tree_model.node(leaf).item.stable_id == "leaf"
    assert viewer.tree_widget.select(leaf)
    assert viewer.details_model.text == "needle"

    viewer.page_selector.selected_index = 0
    assert viewer.table_root.visible and not viewer.tree_root.visible
    assert viewer.column_model.column_count == 1
    assert viewer.table_model.row_count == 1
    assert viewer.filter_input.text == "type.00001"

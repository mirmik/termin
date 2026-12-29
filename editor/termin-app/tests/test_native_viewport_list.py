from unittest.mock import Mock

from termin.editor_core.viewport_list_model import ViewportListController
from termin.editor_native.viewport_list import build_native_viewport_list
from termin.gui_native import Rect


def test_native_viewport_list_projects_selection_actions_and_rename(viewport_display, text_document):
    display = viewport_display
    viewport, = display.viewports
    controller = ViewportListController()
    controller.set_displays([display])
    controller.set_render_targets([viewport.render_target])
    events = Mock()
    controller.viewport_selected.connect(events.selected)
    controller.display_add_requested.connect(events.add_display)
    controller.viewport_add_requested.connect(events.add_viewport)
    controller.display_remove_requested.connect(events.remove_display)

    panel = build_native_viewport_list(
        text_document, controller, viewport=lambda: Rect(0, 0, 800, 600),
        request_render=events.render, show_input=events.rename,
    )
    assert panel.tree_widget.visible_count == 4
    assert panel.status_bar.text == "Displays: 1 | Viewports: 1 | Targets: 1"

    viewport_id = controller.viewport_stable_id(viewport)
    panel.tree_widget.select(panel.id_nodes[viewport_id])
    events.selected.assert_called_once()
    assert controller.viewport_stable_id(events.selected.call_args.args[0]) == viewport_id

    panel.context_id = controller.display_stable_id(display)
    panel.execute_action("add-display")
    panel.execute_action("add-viewport")
    panel.execute_action("remove")
    events.add_display.assert_called_once_with()
    events.add_viewport.assert_called_once_with(display)
    events.remove_display.assert_called_once_with(display)

    panel.context_id = viewport_id
    panel.execute_action("rename")
    events.rename.assert_called_once()
    title, prompt, default, finish = events.rename.call_args.args
    assert (title, prompt, default) == ("Rename Viewport", "Name:", "Game")
    finish("Renamed")
    assert viewport.name == "Renamed"
    node = panel.id_nodes[viewport_id]
    assert panel.tree_model.node(node).item.text == "Renamed (Main)"
    assert panel.tree_widget.selected_node == node
    assert text_document.destroy_widget_recursive(panel.root.handle)

from unittest.mock import Mock, patch

from termin.editor_core.dialog_service import DialogService
from termin.editor_core.scene_hierarchy_model import SceneHierarchyController
from termin.editor_core.undo_stack import UndoStack
from termin.editor_native.scene_tree import build_native_scene_tree
from termin.gui_native import Rect, TreeDropPosition


def _tree(scene, document, *, dialog=None, selected=None):
    controller = SceneHierarchyController(
        scene,
        undo_handler=UndoStack().push,
        dialog_service=dialog or Mock(spec=DialogService),
        on_object_selected=selected or Mock(),
    )
    bounds = Rect(0, 0, 420, 320)
    tree = build_native_scene_tree(document, controller, viewport=lambda: bounds, request_render=Mock())
    assert document.add_root(tree.root.handle)
    document.layout_roots(bounds)
    return tree


def test_native_scene_tree_projects_selection_actions_and_drag_drop(scene, text_document):
    parent = scene.create_entity("parent")
    child = parent.create_child("child")
    sibling = scene.create_entity("sibling")
    dialog = Mock(spec=DialogService)
    selected = Mock()
    tree = _tree(scene, text_document, dialog=dialog, selected=selected)
    assert tree.tree_model.node_count == 3
    commands = {command.data.stable_id: command.data for command in tree.toolbar_model.commands}
    assert commands["add-root"].icon_id == "add" and not commands["add-root"].label
    assert commands["collapse-all"].icon_id == "collapse-all"
    assert commands["refresh"].icon_id == "refresh"
    assert commands["refresh"].shortcut == "F5"

    tree.tree_widget.select(tree.id_nodes[child.uuid])
    selected.assert_called_once_with(child)
    assert tree.controller.snapshot().selected_id == child.uuid

    tree.select_object(child)
    assert tree.tree_widget.expanded(tree.id_nodes[parent.uuid])
    assert tree.tree_widget.selected_node == tree.id_nodes[child.uuid]
    tree.collapse_all()
    assert not tree.controller.snapshot().expanded_ids
    assert not tree.tree_widget.expanded(tree.id_nodes[parent.uuid])
    assert tree.tree_widget.selected_node == tree.id_nodes[child.uuid]

    tree.activate_node(tree.id_nodes[sibling.uuid])
    dialog.show_input.call_args.kwargs["on_result"]("renamed")
    assert sibling.name == "renamed"
    assert tree.tree_model.node(tree.id_nodes[sibling.uuid]).item.text == "renamed"

    tree.request_render.reset_mock()
    tree.drop_node(tree.id_nodes[sibling.uuid], tree.id_nodes[parent.uuid], TreeDropPosition.Inside)
    assert sibling.transform.parent.entity.uuid == parent.uuid
    assert tree.tree_model.node(tree.id_nodes[sibling.uuid]).parent == tree.id_nodes[parent.uuid]
    tree.request_render.assert_called()


def test_native_scene_tree_external_drop_hit_testing(scene, text_document):
    root = scene.create_entity("root")
    tree = _tree(scene, text_document)
    bounds = tree.tree_root.bounds
    x, y = bounds.x + 10, bounds.y + 14
    with patch.object(tree.controller, "drop_project_file") as drop:
        assert not tree.drop_file("texture.png", x, y)
        assert not tree.drop_file("model.glb", bounds.x + bounds.width, y)
        drop.assert_not_called()
        assert tree.drop_file("model.GLB", x, y)
        drop.assert_called_once_with("model.GLB", ".glb", root.uuid, "inside")

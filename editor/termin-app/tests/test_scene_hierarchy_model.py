from __future__ import annotations

from unittest.mock import Mock

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.dialog_service import DialogService
from termin.editor_core.scene_hierarchy_model import SceneHierarchyController
from termin.editor_core.undo_stack import UndoStack
from termin.scene import TcScene


@pytest.fixture(scope="module", autouse=True)
def player_runtime():
    bootstrap_player()
    yield
    shutdown_player()


@pytest.fixture
def scene():
    value = TcScene.create("scene-hierarchy-model-test")
    yield value
    value.destroy()


def _controller(scene, *, dialog=None, on_selected=None):
    stack = UndoStack()
    controller = SceneHierarchyController(
        scene,
        undo_handler=stack.push,
        dialog_service=dialog or Mock(spec=DialogService),
        on_object_selected=on_selected or Mock(),
    )
    return controller, stack


def test_snapshot_is_preorder_and_selection_expands_ancestors(scene) -> None:
    root = scene.create_entity("root")
    child = scene.create_entity("child")
    grandchild = scene.create_entity("grandchild")
    child.transform.set_parent(root.transform)
    grandchild.transform.set_parent(child.transform)
    scene.create_entity("other")

    selected = Mock()
    controller, _ = _controller(scene, on_selected=selected)
    snapshot = controller.select_object(grandchild)

    assert [node.name for node in snapshot.nodes] == ["root", "child", "grandchild", "other"]
    assert snapshot.selected_id == grandchild.uuid
    assert snapshot.expanded_ids == {root.uuid, child.uuid}
    selected.assert_called_once_with(grandchild)
    assert snapshot.status == "Scene entities: 4"

    saved = controller.get_expanded_entity_uuids()
    assert set(saved) == snapshot.expanded_ids
    assert controller.collapse_all().expanded_ids == frozenset()
    assert controller.set_expanded(root.uuid, True).expanded_ids == {root.uuid}
    restored = controller.set_expanded_entity_uuids([*saved, "missing"])
    assert restored.expanded_ids == snapshot.expanded_ids


def test_context_actions_are_undoable_and_refresh_projection(scene) -> None:
    entity = scene.create_entity("source")
    dialog = Mock(spec=DialogService)
    controller, stack = _controller(scene, dialog=dialog)

    controller.execute_context_action("rename", entity.uuid)
    assert entity.name == "source" and not stack.can_undo
    dialog.show_input.call_args.kwargs["on_result"]("renamed")
    assert entity.name == "renamed"
    assert controller.snapshot().nodes[0].name == "renamed"

    controller.execute_context_action("toggle-visible", entity.uuid)
    assert not entity.visible
    assert not controller.snapshot().nodes[0].visible

    stack.undo()
    assert entity.visible
    assert controller.rebuild().nodes[0].visible

    stack.undo()
    assert entity.name == "source"
    assert controller.rebuild().nodes[0].name == "source"


def test_internal_drop_reparents_reorders_and_rejects_cycles(scene) -> None:
    parent = scene.create_entity("parent")
    first = scene.create_entity("first")
    second = scene.create_entity("second")
    child = scene.create_entity("child")
    child.transform.set_parent(parent.transform)

    controller, stack = _controller(scene)
    snapshot = controller.drop_entity(second.uuid, first.uuid, "before")
    assert [node.name for node in snapshot.nodes] == ["parent", "child", "second", "first"]
    assert [item["name"] for item in scene.serialize()["entities"]] == [
        "parent",
        "second",
        "first",
    ]

    snapshot = controller.drop_entity(first.uuid, parent.uuid, "inside")
    assert first.transform.parent.entity.uuid == parent.uuid
    assert [node.name for node in snapshot.nodes] == ["parent", "child", "first", "second"]
    assert [item["name"] for item in scene.serialize()["entities"][0]["children"]] == [
        "child",
        "first",
    ]

    stack.undo()
    before = controller.rebuild()
    assert first.transform.parent is None

    with pytest.raises(ValueError, match="cycle"):
        controller.drop_entity(parent.uuid, child.uuid, "inside")
    assert controller.snapshot() == before
    assert parent.transform.parent is None
    stack.redo()
    assert first.transform.parent.entity.uuid == parent.uuid


def test_external_drop_contract_filters_extensions_and_positions(scene) -> None:
    controller, stack = _controller(scene)

    assert controller.can_drop_project_file(".GLB")
    assert controller.can_drop_project_file(".prefab")
    assert not controller.can_drop_project_file(".png")
    with pytest.raises(ValueError, match="unsupported"):
        controller.drop_project_file("texture.png", ".png", None, "root")
    with pytest.raises(ValueError, match="position"):
        controller.drop_project_file("model.glb", ".glb", None, "sideways")
    assert not stack.can_undo
    assert not controller.snapshot().nodes

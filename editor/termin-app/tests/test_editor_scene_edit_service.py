from contextlib import contextmanager
from unittest.mock import Mock

import pytest

from termin.editor_core.editor_commands import RenameEntityCommand
from termin.editor_core.python_executor import EditorPythonExecutor
from termin.editor_core.scene_edit_service import EditorSceneEditService
from termin.editor_core.undo_history_model import UndoHistoryController
from termin.editor_core.undo_stack import UndoStack
from termin.geombase import Quat
from termin.scene import TcScene


@pytest.fixture
def entity(scene):
    return scene.create_entity("entity")


@contextmanager
def _copy(scene):
    other = TcScene.create("document", scene.uuid)
    try:
        other.load_from_data(scene.serialize())
        yield other
    finally:
        other.destroy()


def _service(selected, push, refresh=lambda: None, *, scene_provider=None):
    return EditorSceneEditService(
        get_selected_entity=lambda: selected, push_undo_command=push,
        request_viewport_update=refresh, scene_provider=scene_provider,
    )


def test_script_and_explicit_edits_merge_and_preserve_omitted_fields(entity):
    stack, refresh = UndoStack(), Mock()
    service = _service(entity, stack.push, refresh)
    executor = EditorPythonExecutor(lambda: {"scene_edit": service})
    script = executor.execute_script(
        "scene_edit.set_selected_local_transform(position=(1, 2, 3), scale=Vec3(2, 3, 4))"
    )
    assert script.ok, script.error
    result = service.set_entity_local_transform(entity, rotation=Quat(0, 0, 2, 0), merge=True)
    assert result["changed"] and result["local_space"] and result["entity_uuid"] == entity.uuid
    assert result["position"] == (1, 2, 3) and result["scale"] == (2, 3, 4)
    assert result["rotation"] == (0, 0, 1, 0)
    assert not service.set_selected_local_transform(rotation=result["rotation"])["changed"]
    assert refresh.call_count == 2 and len(stack) == 1

    stack.undo()
    assert tuple(entity.transform.local_position()) == (0, 0, 0)
    stack.redo()
    pose = entity.transform.local_pose()
    assert tuple(pose.lin) == result["position"] and tuple(pose.scale) == result["scale"]
    assert pose.ang.z == 1


def test_play_copy_rejects_inactive_entity_and_has_its_own_history(scene, entity):
    original = UndoStack()
    history = UndoHistoryController(original, scene=scene)
    snapshots = []
    history.changed.connect(snapshots.append)
    service = _service(entity, original.push)
    service.set_selected_local_transform(position=(0, 0, 1.5))
    service.set_selected_local_transform(position=(0, 0, 2))
    original.undo()

    with _copy(scene) as playing:
        history.set_scene(playing)
        copy = playing.get_entity(entity.uuid)
        service = _service(copy, history.stack.push, scene_provider=lambda: playing)
        with pytest.raises(RuntimeError, match="active scene"):
            service.set_entity_local_transform(entity, position=(0, 0, 3))
        assert not history.stack.can_undo and not history.stack.can_redo
        assert not snapshots[-1].done
        service.set_selected_local_transform(position=(0, 0, 1.25), merge=True)
        assert copy.transform.local_position().z == 1.25
        assert entity.transform.local_position().z == 1.5
        history.stack.undo()
        assert copy.transform.local_position().z == 1.5
        history.stack.redo()
        history.set_scene(TcScene(scene.scene_handle()))
        assert history.stack is original
        assert len(snapshots[-1].done) == len(snapshots[-1].undone) == 1
        history.stack.redo()
        assert entity.transform.local_position().z == 2
        assert copy.transform.local_position().z == 1.25


def test_reloading_a_closed_document_discards_its_history(scene, entity):
    history = UndoHistoryController(UndoStack())
    with _copy(scene) as first:
        history.set_scene(first)
        history.stack.push(RenameEntityCommand(first.get_entity(entity.uuid), entity.name, "Old"))
        history.set_scene(None)
        assert not history.stack.can_undo
        history.set_scene(first)
        assert history.stack.can_undo
        history.set_scene(None)
    with _copy(scene) as reopened:
        history.set_scene(reopened)
        assert not history.stack.can_undo and not history.stack.can_redo


def test_shared_stack_cannot_merge_edits_by_uuid_across_scenes(scene, entity):
    stack = UndoStack()
    service = _service(entity, stack.push)
    with _copy(scene) as playing:
        copy = playing.get_entity(entity.uuid)
        service.set_selected_local_transform(position=(0, 0, 1.5))
        service.set_entity_local_transform(copy, position=(0, 0, 1.25), merge=True)
        stack.undo()
        assert copy.transform.local_position().z == 0
        assert entity.transform.local_position().z == 1.5
        stack.push(RenameEntityCommand(entity, entity.name, "Original"))
        stack.push(RenameEntityCommand(copy, copy.name, "Copy"), merge=True)
        stack.undo()
        assert copy.name == "entity" and entity.name == "Original"


def test_only_refresh_failure_leaves_an_undoable_change(entity):
    def blocked(*args):
        raise ValueError("unavailable")

    stack = UndoStack()
    with pytest.raises(RuntimeError, match="Unable to record") as rejected:
        _service(entity, blocked, blocked).set_selected_local_transform(position=(2, 0, 0))
    assert isinstance(rejected.value.__cause__, ValueError)
    assert entity.transform.local_position().x == 0

    with pytest.raises(RuntimeError, match="applied but") as applied:
        _service(entity, stack.push, blocked).set_selected_local_transform(position=(2, 0, 0))
    assert isinstance(applied.value.__cause__, ValueError)
    assert entity.transform.local_position().x == 2
    stack.undo()
    assert entity.transform.local_position().x == 0


def test_missing_selection_and_invalid_pose_leave_history_empty(entity):
    stack, refresh = UndoStack(), Mock()
    with pytest.raises(RuntimeError, match="selected entity is unavailable"):
        _service(None, stack.push, refresh).set_selected_local_transform(position=(1, 2, 3))
    service = _service(entity, stack.push, refresh)
    with pytest.raises(RuntimeError, match="position must be Vec3"):
        service.set_selected_local_transform(position=(1, 2))
    with pytest.raises(RuntimeError, match="zero quaternion"):
        service.set_selected_local_transform(rotation=(0, 0, 0, 0))
    assert not stack.can_undo
    refresh.assert_not_called()

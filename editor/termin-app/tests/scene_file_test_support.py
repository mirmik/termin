"""A scene file controller with native scene ownership and no editor windows."""

from types import SimpleNamespace
from unittest.mock import Mock

import pytest

from termin.editor_core import scene_file_controller
from termin.editor_core.scene_file_controller import SceneFileController
from termin.editor_core.undo_stack import UndoStack
from termin.engine import SceneKey, SceneManager, SceneRole
from termin.project.settings import ProjectSettingsManager
from termin.project_modules import runtime as project_modules_runtime


def authoring_key(identity):
    return SceneKey(identity, SceneRole.AUTHORING)


@pytest.fixture
def scene_editor(tmp_path, monkeypatch):
    manager = SceneManager()
    events = Mock()
    events.manager = Mock(wraps=manager)
    events.prepare.return_value = True
    editor = SimpleNamespace(
        manager=events.manager, events=events, active="old.scene", errors=[],
        original=manager.create_scene(authoring_key("old.scene")),
        dialogs=None, state_io=None, stack=UndoStack(), prefab_lookup=lambda uuid: None,
    )

    def activate(name):
        editor.active = name

    monkeypatch.setattr(ProjectSettingsManager, "instance", lambda: events.settings)
    monkeypatch.setattr(project_modules_runtime, "upgrade_scene_unknown_components", events.upgrade)
    monkeypatch.setattr(scene_file_controller.log, "error", editor.errors.append)
    editor.controller = SceneFileController(
        scene_manager=editor.manager,
        get_prefab_by_uuid=lambda uuid: editor.prefab_lookup(uuid),
        get_dialog_service=lambda: editor.dialogs,
        push_undo_command=editor.stack.push,
        get_editor_scene_name=lambda: editor.active,
        set_editor_scene_name=activate,
        get_scene=lambda: manager.get_scene(authoring_key(editor.active)) if editor.active else None,
        get_project_path=lambda: str(tmp_path),
        get_editor_state_io=lambda: editor.state_io,
        prepare_scene_for_save=events.prepare,
        has_editor_attachment=lambda: True,
        detach_editor_from_scene=events.detach_editor,
        detach_scene_from_render=events.detach_render,
        attach_editor_to_scene=events.attach_editor,
        attach_scene_to_render=events.attach_render,
        get_scene_tree_controller=lambda: None,
        get_inspector_controller=lambda: None,
        observe_scene_events=events.observe,
        on_rendering_changed=events.rendering_changed,
        request_viewport_update=events.viewport_update,
        update_window_title=events.title_update,
    )
    try:
        yield editor
    finally:
        for entry in manager.scene_entries():
            manager.close_scene(entry.key)

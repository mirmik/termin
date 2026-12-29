from types import SimpleNamespace
from unittest.mock import Mock

import pytest

from termin.editor_core.scene_manager_model import SceneManagerController
from termin.engine import SceneKey, SceneRole


EDITOR = SceneKey("Editor", SceneRole.AUTHORING)


@pytest.fixture
def attachment(engine):
    return SimpleNamespace(scene=engine.scene_manager.create_scene(EDITOR, []))


def test_unloading_an_edited_scene_requires_detach(engine, attachment):
    manager = engine.scene_manager
    controller = SceneManagerController(manager, get_editor_attachment=lambda: attachment)
    controller.refresh()
    with pytest.raises(RuntimeError, match="editor-attached"):
        controller.unload_selected()
    assert manager.has_scene(EDITOR)


def test_editor_attach_and_detach_only_notify_on_change(engine, attachment):
    actions = Mock()
    controller = SceneManagerController(
        engine.scene_manager, get_editor_attachment=lambda: attachment, on_editor_attach=actions.attach,
        on_editor_detach=actions.detach, on_changed=actions.changed,
    )
    controller.refresh()
    controller.editor_attach_selected()
    actions.attach.assert_not_called()
    actions.changed.assert_not_called()

    controller.editor_detach()
    attachment.scene = None
    controller.editor_detach()
    actions.detach.assert_called_once_with()
    actions.changed.assert_called_once_with()


def test_rejected_render_attachment_reports_failure_without_notifying(engine):
    engine.scene_manager.create_scene(EDITOR, [])
    attach, changed = Mock(return_value=False), Mock()
    controller = SceneManagerController(engine.scene_manager, on_render_attach=attach, on_changed=changed)
    controller.refresh()
    with pytest.raises(RuntimeError, match="render attach failed"):
        controller.render_attach_selected()
    attach.assert_called_once_with(EDITOR)
    changed.assert_not_called()

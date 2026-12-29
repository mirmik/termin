from unittest.mock import DEFAULT, Mock, call

import pytest

from termin.editor_core.editor_scene_session import EditorSceneSession
from termin.scene import TcScene


@pytest.fixture
def switch(editor_viewport):
    hooks = Mock()
    models = [Mock() for _ in range(4)]
    session = EditorSceneSession(
        editor_viewport.attachment,
        scene_hierarchy=models[0], entity_inspector=models[1],
        scene_properties=models[2], shadow_settings=models[3],
        before_switch=hooks.before, clear_selection=hooks.clear, on_switched=hooks.switched,
    )
    second = TcScene.create("second")
    yield session, second, models, hooks
    editor_viewport.close()
    second.destroy()


def test_scene_switch_rebinds_every_owner_and_detaches(switch):
    session, second, models, hooks = switch
    assert session.attach(second)
    assert session.scene is second
    assert not session.attach(second)
    assert hooks.mock_calls == [call.before(), call.clear(), call.switched(second)]
    assert session.detach()
    assert session.scene is None
    for model in models:
        assert model.set_scene.call_args_list == [call(second), call(None)]


@pytest.mark.parametrize("failure", ["attachment", "notification", "rollback"])
def test_failed_switch_restores_previous_scene_and_preserves_original_error(
    switch, editor_viewport, failure, monkeypatch, caplog,
):
    session, second, models, hooks = switch
    attachment = editor_viewport.attachment
    attachment.set_camera_data({"radius": 17})
    first = session.scene
    error = RuntimeError("switch failed")
    if failure == "attachment":
        monkeypatch.setattr(attachment, "attach", Mock(wraps=attachment.attach, side_effect=[error, DEFAULT]))
    elif failure == "notification":
        hooks.switched.side_effect = [error, None]
    else:
        models[2].set_scene.side_effect = [error, None]
        hooks.switched.side_effect = ValueError("rebind failed")

    with pytest.raises(RuntimeError, match="switch failed"):
        session.attach(second)
    assert session.scene is first
    assert attachment.get_camera_data()["radius"] == 17
    for model in models:
        model.set_scene.assert_called_with(first)
    assert hooks.mock_calls[:2] == [call.before(), call.clear()]
    hooks.switched.assert_called_with(first)
    assert ("Editor scene switch rollback failed" in caplog.text) == (failure == "rollback")


@pytest.mark.parametrize("failure", ["viewport", "notification"])
def test_failed_first_attachment_releases_camera_and_viewport(switch, editor_viewport, failure):
    session, second, models, hooks = switch
    attachment = editor_viewport.attachment
    target = attachment.viewport.render_target
    session.detach()
    hooks.reset_mock()
    if failure == "viewport":
        editor_viewport.rendering_manager.register_viewport_attachment.return_value = False
        message = "Failed to register editor viewport"
    else:
        message = "notification failed"
        hooks.switched.side_effect = [RuntimeError(message), None]
    with pytest.raises(RuntimeError, match=message):
        session.attach(second)
    assert session.scene is None
    assert attachment.camera is None and attachment.viewport is None
    assert target.scene is None and target.camera is None
    for model in models:
        model.set_scene.assert_called_with(None)
    hooks.switched.assert_called_with(None)

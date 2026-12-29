from unittest.mock import Mock

import pytest

from scene_file_test_support import authoring_key, scene_editor as scene_editor
from termin.editor_core.editor_state_io import EditorStateIO


@pytest.mark.parametrize("prepared", [True, None, False], ids=["synchronized", "implicit-success", "failed"])
def test_save_synchronizes_before_serialization_and_reports_completion(scene_editor, tmp_path, prepared):
    key = authoring_key(scene_editor.active)
    path = tmp_path / key.identity
    manager = scene_editor.manager
    assert manager.set_scene_path(key, str(path))
    scene_editor.events.prepare.return_value = prepared
    completions = []

    scene_editor.controller.save_scene(completions.append)

    assert completions == [prepared is not False]
    scene_editor.events.prepare.assert_called_once_with(key.identity)
    if prepared is False:
        manager.save_scene.assert_not_called()
        assert not path.exists()
        assert any("Failed to synchronize scene state" in message and key.identity in message
                   for message in scene_editor.errors)
    else:
        order = [name for name, _, _ in scene_editor.events.method_calls]
        assert order.index("prepare") < order.index("manager.save_scene")
        manager.save_scene.assert_called_once_with(key, str(path))
        assert path.is_file()


@pytest.mark.parametrize("cancel", [True, False], ids=["cancel", "save"])
def test_first_save_of_new_scene_waits_for_dialog_result(scene_editor, tmp_path, cancel):
    scene_editor.controller.do_new_scene()
    scene_editor.dialogs = Mock()
    manager = scene_editor.manager
    source = authoring_key(scene_editor.active)
    assert not manager.get_scene_path(source)
    completions = []
    scene_editor.controller.save_scene(completions.append)

    assert not completions, scene_editor.errors
    manager.save_scene.assert_not_called()
    scene_editor.dialogs.show_save_file.assert_called_once()
    choose = scene_editor.dialogs.show_save_file.call_args.kwargs["on_result"]
    path = tmp_path / "saved.scene"
    choose(None if cancel else str(path))
    assert completions == [not cancel]
    if cancel:
        manager.rekey_scene.assert_not_called()
        manager.save_scene.assert_not_called()
        assert scene_editor.active == source.identity
    else:
        target = authoring_key(path.name)
        manager.rekey_scene.assert_called_once_with(source, target)
        assert scene_editor.active == target.identity
        manager.save_scene.assert_called_once_with(target, str(path))
        assert path.is_file()
        assert manager.get_scene_path(target) == str(path)

        # A second Save goes straight to the selected file.
        manager.save_scene.reset_mock()
        scene_editor.controller.save_scene(completions.append)
        assert completions == [True, True]
        scene_editor.dialogs.show_save_file.assert_called_once()
        manager.save_scene.assert_called_once_with(target, str(path))


def test_failed_save_as_preserves_target_editor_state(scene_editor, tmp_path):
    original_key = authoring_key(scene_editor.active)
    manager = scene_editor.manager
    manager.save_scene.return_value = False
    scene_editor.state_io = EditorStateIO(None)
    target = tmp_path / "Levels" / "Main.scene"
    state_path = tmp_path / "project_settings" / ".scene_editor_state" / "Levels" / "Main.scene.json"
    state_path.parent.mkdir(parents=True)
    state_path.write_text('{"camera": {"radius": 4.0}}', encoding="utf-8")

    assert not scene_editor.controller.save_scene_to_file(str(target))
    assert EditorStateIO.read(state_path) == {"camera": {"radius": 4.0}}
    assert list(state_path.parent.iterdir()) == [state_path]
    manager.save_scene.assert_called_once_with(authoring_key("Levels/Main.scene"), str(target))
    assert scene_editor.active == original_key.identity
    assert manager.get_scene(original_key).equal(scene_editor.original)


@pytest.mark.parametrize(("destination", "diagnostic"), [
    ("Scenes/saved.scene", "destination identity is already open"),
    ("../outside.scene", "outside project root"),
])
def test_save_as_rejects_invalid_target_before_rekey(scene_editor, tmp_path, destination, diagnostic):
    manager = scene_editor.manager
    if destination == "Scenes/saved.scene":
        manager.create_scene(authoring_key(destination))

    assert not scene_editor.controller.save_scene_to_file(str(tmp_path / destination))
    manager.rekey_scene.assert_not_called()
    manager.save_scene.assert_not_called()
    assert any(diagnostic in message for message in scene_editor.errors), scene_editor.errors

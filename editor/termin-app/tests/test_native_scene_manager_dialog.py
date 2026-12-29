from unittest.mock import Mock

from termin.editor_core.scene_manager_model import SceneManagerController, SceneMode
from termin.editor_native.dialog_service import NativeDialogService
from termin.editor_native.scene_manager_dialog import build_native_scene_manager_dialog
from termin.engine import SceneKey, SceneRole
from termin.gui_native import Rect


def test_scene_manager_plays_copies_and_unloads_by_role(
    engine, text_document, request_ui_render, open_dialog, click_label,
):
    manager = engine.scene_manager
    authoring = SceneKey("Shared", SceneRole.AUTHORING)
    runtime = SceneKey("Shared", SceneRole.RUNTIME)
    manager.create_scene(authoring, [])
    handle = manager.create_scene(runtime, []).scene_handle()
    dialogs = NativeDialogService(
        text_document, viewport=lambda: Rect(0, 0, 1000, 700), request_render=request_ui_render,
    )
    changed = Mock()
    dialog = open_dialog(
        build_native_scene_manager_dialog, SceneManagerController(manager, on_changed=changed), dialog_service=dialogs,
    )
    scenes = dialog.scenes
    assert scenes.item_count == 2 and "AUTHORING" in scenes.selected_text
    scenes.selected_index = next(i for i in range(scenes.item_count) if "RUNTIME" in scenes.item_text(i))
    assert f"{handle.index}:{handle.generation}" in dialog.details.text
    click_label("Play")
    assert manager.get_mode(runtime) == SceneMode.PLAY
    assert manager.get_mode(authoring) != SceneMode.PLAY
    assert dialog.snapshot.playing_count == 1

    click_label("Duplicate")
    click_label("OK")
    copied = SceneKey("Shared_copy", SceneRole.RUNTIME)
    assert dialog.snapshot.selected_key == copied and manager.has_scene(copied)
    click_label("Unload")
    click_label("Cancel")
    assert manager.has_scene(copied)
    click_label("Unload")
    click_label("Unload")
    assert not manager.has_scene(copied)
    assert {row.key for row in dialog.snapshot.scenes} == {authoring, runtime}
    assert changed.call_count == 3

import pytest

from termin.editor_core.debug_geometry import legacy_debug_geometry
from termin.editor_core.editor_state_io import EditorStateIO
from termin.scene import TcScene


@pytest.mark.parametrize("embedded", [None, {"position": [1, 2, 3]}], ids=["metadata", "embedded"])
def test_embedded_camera_takes_precedence_and_legacy_metadata_is_removed(embedded):
    legacy = {"position": [9, 8, 7], "editor_entities": {"camera": []}}
    scene_data = {"metadata": {"termin": {"editor": {"entities_data": legacy}}}}
    file_data = {"scene": scene_data}
    if embedded is not None:
        file_data["editor"] = {"camera": embedded}

    assert EditorStateIO.take_legacy_state(file_data, scene_data) == {"camera": embedded or legacy}
    assert scene_data == {}


def test_migrate_legacy_colliders_and_navmesh_camera_fields():
    fields = {
        "type": "EditorCameraUIController",
        "data": {"colliders_enabled": True, "navmesh_enabled": False, "ortho_enabled": True},
    }
    expected = {"physics.colliders": True, "navigation.navmesh": False}
    assert legacy_debug_geometry({"editor_entities": {"camera": [fields]}}) == expected
    assert legacy_debug_geometry({"editor_ui": [fields]}) == expected


def test_attachment_migrates_camera_and_keeps_each_live_scene_separate(editor_viewport, editor_scene):
    attachment = editor_viewport.attachment
    attachment.detach(save_state=False)
    legacy = {"position": [4, 5, 6], "rotation": [0, 0, 0, 1]}
    editor_scene.set_metadata({
        "termin": {"editor": {"entities_data": legacy, "viewport_camera_name": "camera"}},
        "label": "Authored scene",
    })
    attachment.attach(editor_scene)
    assert attachment.get_camera_data()["position"] == legacy["position"]
    assert editor_scene.get_metadata() == {"label": "Authored scene"}

    state = EditorStateIO(attachment)
    state.apply({"camera": {**legacy, "position": [7, 8, 9]}})
    camera = attachment.get_camera_data()
    assert state.collect() == {"camera": camera}
    other = TcScene.create("other", editor_scene.uuid)
    try:
        attachment.attach(other)
        assert editor_scene.get_metadata() == {"label": "Authored scene"}
        assert attachment.get_camera_data()["position"] != [7, 8, 9]
    finally:
        attachment.detach()
        other.destroy()
    attachment.attach(editor_scene)
    assert attachment.get_camera_data()["position"] == [7, 8, 9]

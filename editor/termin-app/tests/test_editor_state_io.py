from __future__ import annotations

from termin.editor_core.editor_state_io import EditorStateIO
from termin.editor_core.editor_scene_attachment import EditorSceneAttachment
from termin.editor_core.debug_geometry import legacy_debug_geometry


def test_extract_prefers_embedded_camera_over_legacy_scene_metadata() -> None:
    canonical = {"position": [1, 2, 3], "rotation": [0, 0, 0, 1]}
    legacy = {"position": [9, 8, 7], "rotation": [0, 0, 1, 0]}
    scene_data = {"metadata": {"termin": {"editor": {"entities_data": legacy}}}}
    file_data = {"scene": scene_data, "editor": {"camera": canonical}}

    assert EditorStateIO.take_legacy_state(file_data, scene_data)["camera"] == canonical
    assert scene_data == {}


def test_extract_migrates_legacy_camera_from_scene_metadata() -> None:
    legacy = {
        "position": [9, 8, 7],
        "rotation": [0, 0, 1, 0],
        "editor_entities": {"camera": []},
    }
    scene_data = {"metadata": {"termin": {"editor": {"entities_data": legacy}}}}
    file_data = {"scene": scene_data}

    assert EditorStateIO.take_legacy_state(file_data, scene_data)["camera"] == legacy
    assert scene_data == {}


def test_migrate_legacy_colliders_and_navmesh_camera_fields() -> None:
    fields = {
        "type": "EditorCameraUIController",
        "data": {"colliders_enabled": True, "navmesh_enabled": False, "ortho_enabled": True},
    }
    expected = {"physics.colliders": True, "navigation.navmesh": False}
    assert legacy_debug_geometry({"editor_entities": {"camera": [fields]}}) == expected
    assert legacy_debug_geometry({"editor_ui": [fields]}) == expected


def test_collect_keeps_camera_only_in_canonical_editor_state() -> None:
    camera = {
        "position": [1, 2, 3],
        "rotation": [0, 0, 0, 1],
        "editor_entities": {
            "camera": [
                {
                    "source_id": "stable-camera",
                    "type": "CameraComponent",
                    "data": {},
                }
            ]
        },
    }

    class Attachment:
        def get_camera_data(self):
            return camera

    state_io = EditorStateIO(Attachment())

    assert state_io.collect() == {"camera": camera}


def test_attachment_caches_camera_without_writing_scene_metadata() -> None:
    camera = {"position": [1, 2, 3], "rotation": [0, 0, 0, 1]}

    class Handle:
        index = 7
        generation = 11

    class Scene:
        def scene_handle(self):
            return Handle()

        def set_metadata_value(self, *_args):
            raise AssertionError("editor camera must not be written to scene metadata")

    class CameraManager:
        def get_camera_data(self):
            return camera

    attachment = object.__new__(EditorSceneAttachment)
    attachment._attached_scene = Scene()
    attachment._camera_manager = CameraManager()
    attachment._camera_state_by_scene = {}

    attachment.save_state()

    assert attachment._camera_state_by_scene == {(7, 11): camera}


def test_attachment_takes_and_clears_legacy_scene_camera() -> None:
    legacy = {"position": [4, 5, 6], "rotation": [0, 0, 0, 1]}

    class Scene:
        def __init__(self) -> None:
            self.metadata = {
                "termin": {"editor": {"entities_data": legacy, "viewport_camera_name": "camera"}},
                "label": "Authored scene",
            }

        def get_metadata(self):
            return self.metadata

        def set_metadata(self, metadata: dict) -> None:
            self.metadata = metadata

    scene = Scene()

    assert EditorSceneAttachment._take_legacy_camera_data(scene) == legacy
    assert scene.metadata == {"label": "Authored scene"}

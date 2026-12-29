from unittest.mock import Mock, call

import pytest

from termin.editor_core.inspector_model import InspectorKind, InspectorModel
from termin.editor_core.project_browser_model import ProjectBrowserController
from termin.editor_core.project_file_action_controller import ProjectFileActionController
from termin.image import SUPPORTED_RGBA8_EXTENSIONS


@pytest.fixture
def browser(resource_manager):
    events = Mock()
    inspector = InspectorModel(resource_manager)
    inspector.changed.connect(lambda model: events.inspect_file(model.kind, model.extras["file_path"]))
    actions = ProjectFileActionController(
        load_scene_from_file=events.load_scene, open_prefab=events.open_prefab,
        open_in_text_editor=events.open_text, get_inspector_model=lambda: inspector,
    )
    return ProjectBrowserController(
        on_file_selected=actions.select_file, on_file_activated=actions.activate_file,
    ), events


def test_activation_opens_scene_prefab_or_text_editor(browser, tmp_path):
    controller, events = browser
    for name in ("Main.scene", "Tree.prefab", "script.py"):
        (tmp_path / name).touch()
    entries = controller.set_root(tmp_path).entries
    indices = {entry.name: i for i, entry in enumerate(entries)}
    controller.activate_entry(indices["Main.scene"])
    controller.activate_entry(indices["Tree.prefab"])
    controller.activate_entry(indices["script.py"])
    assert events.mock_calls == [
        call.load_scene(str(tmp_path / "Main.scene")),
        call.open_prefab(str(tmp_path / "Tree.prefab")),
        call.open_text(str(tmp_path / "script.py")),
    ]


def test_selection_opens_the_inspector_for_the_displayed_asset_type(browser, tmp_path):
    controller, events = browser
    formats = {
        ".material": ("Material", InspectorKind.MATERIAL),
        ".pipeline": ("Pipeline", InspectorKind.PIPELINE),
        ".obj": ("Mesh", InspectorKind.MESH),
        ".stl": ("Mesh", InspectorKind.MESH),
        ".glb": ("GLB", InspectorKind.GLB),
        ".gltf": ("GLTF", InspectorKind.GLB),
        **{suffix: ("Texture", InspectorKind.TEXTURE) for suffix in SUPPORTED_RGBA8_EXTENSIONS},
    }
    extensions = formats.keys() | {".bmp", ".tga", ".hdr", ".exr"}
    for extension in extensions:
        (tmp_path / f"Asset{extension.upper()}").touch()

    entries = controller.set_root(tmp_path).entries
    assert {entry.path.suffix.lower() for entry in entries} == extensions
    expected = []
    for index, entry in enumerate(entries):
        extension = entry.path.suffix.lower()
        controller.select_entry(index)
        if extension in formats:
            label, kind = formats[extension]
            assert entry.subtitle == label, entry.name
            expected.append(call.inspect_file(kind, str(entry.path)))
        else:
            assert entry.subtitle != "Texture", entry.name
    assert events.mock_calls == expected

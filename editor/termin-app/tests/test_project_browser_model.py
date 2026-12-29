from unittest.mock import Mock, call

import pytest

from termin.editor_core.project_browser_model import ProjectBrowserController
from termin.editor_core.project_operations import ProjectOperations
from termin.project.settings import ProjectSettingsManager


def test_navigation_filters_and_sorts_project_entries(tmp_path, monkeypatch):
    manager = ProjectSettingsManager()
    manager.settings.ignored_resource_paths = ["tests"]
    monkeypatch.setattr(ProjectSettingsManager, "instance", lambda: manager)
    for name in ("Assets/Nested", "Scripts", ".hidden", "tests"):
        (tmp_path / name).mkdir(parents=True)
    for name in ("Main.scene", "archive.zip", "script.py", "image.png", "music.flac"):
        (tmp_path / name).touch()

    browser = ProjectBrowserController()
    root = browser.set_root(tmp_path)
    names = [entry.name for entry in root.entries]
    assert names == [
        "Assets", "Scripts", "archive.zip", "image.png", "Main.scene", "music.flac", "script.py",
    ]
    assert root.status == "2 directories | 5 files"
    entries = {entry.name: entry for entry in root.entries}
    assert entries["archive.zip"].icon_kind == "archive"
    assert entries["image.png"].icon_kind == "image"
    assert entries["script.py"].icon_kind == "code"
    assert entries["music.flac"].subtitle == "Audio"
    assert browser.drag_payload(names.index("Main.scene")) == {
        "extension": ".scene", "path": str(tmp_path / "Main.scene"), "name": "Main.scene",
    }

    assets = tmp_path / "Assets"
    nested = browser.activate_entry(names.index("Assets"))
    assert nested.selected_directory == assets and nested.breadcrumb[-1] == ("Assets", assets)
    assert browser.has_directory_children(assets)
    assert browser.go_up().selected_directory == tmp_path


def test_navigation_and_creation_require_a_visible_project_directory(tmp_path):
    browser = ProjectBrowserController(operations=Mock(spec=ProjectOperations))
    with pytest.raises(NotADirectoryError):
        browser.set_root(tmp_path / "missing")
    browser.set_root(tmp_path)
    hidden = tmp_path / ".hidden"
    (hidden / "nested").mkdir(parents=True)
    for path in (tmp_path.parent, hidden, hidden / "nested", tmp_path / "missing"):
        with pytest.raises(ValueError, match="outside"):
            browser.navigate(path)
        with pytest.raises(ValueError, match="outside"):
            browser.execute_directory_context_action("create-file", path)
        menu = browser.directory_context_actions(path)
        assert not any(a.enabled for a in menu if a.stable_id.startswith("create-"))


def test_mutations_target_the_entry_current_folder_or_tree_folder(tmp_path):
    assets = tmp_path / "Assets"
    assets.mkdir()
    glb = tmp_path / "actor.glb"
    glb.touch()
    operations = Mock(spec=ProjectOperations)
    refresh, navigate, delete = Mock(), Mock(), Mock()
    browser = ProjectBrowserController(operations=operations, delete_path=delete)
    browser.set_mutation_refresh(refresh)
    browser.set_mutation_navigation(navigate)
    root = browser.set_root(tmp_path)
    index = next(i for i, entry in enumerate(root.entries) if entry.path == glb)
    enabled = {a.stable_id for a in browser.context_actions(index) if a.enabled}
    assert {"rename", "extract-glb", "delete", "create-material", "create-tileset", "create-tilemap"} <= enabled

    for action in ("rename", "extract-glb", "delete"):
        browser.execute_context_action(action, index)
    browser.execute_context_action("create-material", -1)
    for action in ("create-tileset", "create-tilemap", "create-file"):
        browser.execute_directory_context_action(action, assets)
    assert operations.method_calls == [
        call.rename_item(glb, refresh), call.extract_glb(glb, refresh, navigate),
        call.create_material(tmp_path, refresh), call.create_tile_set(assets, refresh),
        call.create_tile_map(assets, refresh), call.create_file(assets, refresh),
    ]
    delete.assert_called_once_with(glb, refresh)

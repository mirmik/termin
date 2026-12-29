from dataclasses import replace
from unittest.mock import Mock

import pytest

from termin.editor_core.project_settings_model import ProjectSettingsController, RENDER_SYNC_MODES
from termin.project.settings import ProjectSettingsManager


def _manager(path):
    manager = ProjectSettingsManager()
    manager.set_project_path(path)
    return manager


def test_project_settings_persist_normalized_values_and_notify_only_effective_changes(tmp_path):
    resources, render = Mock(), Mock()
    controller = ProjectSettingsController(
        _manager(tmp_path), on_resource_settings_changed=resources, on_render_settings_changed=render,
    )
    initial = controller.load()
    changes = replace(
        initial, render_sync_mode=next(mode for mode in RENDER_SYNC_MODES if mode != initial.render_sync_mode),
        build_output_dir=" generated\\desktop ", ignored_resource_paths=(" cache ", "cache", "generated/assets"),
    )
    expected = replace(changes, build_output_dir="generated/desktop", ignored_resource_paths=("cache", "generated/assets"))
    assert controller.save(changes) == expected
    assert ProjectSettingsController(_manager(tmp_path)).load() == expected
    controller.save(changes)
    resources.assert_called_once_with()
    render.assert_called_once_with()


def test_player_window_keeps_omitted_options_without_notifying_resources(tmp_path):
    resources = Mock()
    controller = ProjectSettingsController(_manager(tmp_path), on_resource_settings_changed=resources)
    first = controller.set_player_window(1280, 720, True, True, 90, software_cursor=True)
    assert first.player_target_fps == 90 and first.player_software_cursor
    assert controller.set_player_window(800, 600, False, False) == replace(
        first, player_width=800, player_height=600, player_fullscreen=False, player_vsync=False,
    )
    resources.assert_not_called()


def test_project_settings_controller_requires_open_project():
    with pytest.raises(RuntimeError, match="no project is open"):
        ProjectSettingsController(ProjectSettingsManager()).load()

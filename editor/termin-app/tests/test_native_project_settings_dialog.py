import gc
import weakref
from dataclasses import replace
from unittest.mock import Mock

import pytest

from termin.editor_core.project_settings_model import ProjectSettingsController
from termin.editor_native.dialog_service import NativeDialogService
from termin.editor_native.metrics import EDITOR_UI_METRICS
from termin.editor_native.project_settings_dialog import build_native_project_settings_dialog
from termin.gui_native import Rect
from termin.project.settings import ProjectSettingsManager
from termin.project.world_controller_selection import ProjectWorldControllerSelection


def test_native_project_settings_dialog_saves_reopens_and_releases(tmp_path, text_document):
    manager = ProjectSettingsManager()
    manager.set_project_path(tmp_path)
    resources, render = Mock(), Mock()
    controller = ProjectSettingsController(manager, on_resource_settings_changed=resources)
    ui = {"viewport": lambda: Rect(0, 0, 900, 650), "request_render": render}
    dialog = build_native_project_settings_dialog(
        text_document, controller, dialog_service=NativeDialogService(text_document, **ui), **ui,
    )

    assert dialog.show()
    root = dialog.dialog.widget.children[0]
    first_row = root.children[0]
    assert first_row.bounds.height == EDITOR_UI_METRICS.field_row
    assert first_row.children[0].bounds.width == EDITOR_UI_METRICS.form_label
    assert root.children[-1].bounds.height == EDITOR_UI_METRICS.status_row
    initial = controller.load()
    assert initial.world_controller is None
    dialog.build_output.text = "out"
    dialog.application_id.text = "com.example.native"
    dialog.application_label.text = "Native Game"
    dialog.version_code.value = 9
    dialog.version_name.text = "3.0"
    dialog.world_controller_module.text = " avalon.game "
    with pytest.raises(ValueError, match="world_controller.type"):
        dialog.save()
    assert controller.load() == initial
    resources.assert_not_called()

    dialog.world_controller_type.text = " avalon.GameDirector "
    dialog.ignored_paths.text = "cache\ngenerated/assets"
    dialog.player_width.value = 1600
    dialog.player_height.value = 900
    dialog.player_fullscreen.checked = False
    assert dialog.player_target_fps.value == 0
    assert not dialog.player_software_cursor.checked
    dialog.player_software_cursor.checked = True
    dialog.player_target_fps.value = 120
    dialog.player_vsync.checked = False
    assert dialog.dialog.activate("close")

    expected = replace(
        initial, build_output_dir="out", application_id="com.example.native", application_label="Native Game",
        version_code=9, version_name="3.0", ignored_resource_paths=("cache", "generated/assets"),
        world_controller=ProjectWorldControllerSelection("avalon.game", "avalon.GameDirector"),
        player_width=1600, player_height=900, player_fullscreen=False, player_vsync=False,
        player_target_fps=120, player_software_cursor=True,
    )
    assert controller.load() == expected
    resources.assert_called_once_with()
    assert dialog.show()
    assert dialog.snapshot() == expected

    dialog.world_controller_module.text = ""
    dialog.world_controller_type.text = ""
    dialog.save()
    assert controller.load() == replace(expected, world_controller=None)
    resources.assert_called_once_with()

    dialog.close()
    assert text_document.live_widget_count == 0
    reference = weakref.ref(dialog)
    del dialog
    gc.collect()
    assert reference() is None
    render.assert_called()

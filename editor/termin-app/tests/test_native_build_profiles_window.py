from dataclasses import replace
from pathlib import Path
from unittest.mock import Mock

import pytest

from termin.editor_core.build_profiles_model import (
    BuildProfileAction as Action,
    BuildProfileActionService,
    BuildProfileStorePersistence,
    BuildProfilesController,
)
from termin.editor_native.build_profiles_window import (
    build_native_build_profiles_window,
    default_build_profile_templates,
)
from termin.gui_native import DrawCommandType, DrawList, PaintContext, Rect
from termin.project_build import ProfileDiagnostic, QuestOpenXRTarget


@pytest.fixture
def store(tmp_path):
    return BuildProfileStorePersistence(tmp_path, tmp_path / "project_settings" / "build_profiles.json")


@pytest.fixture
def actions():
    service = Mock(spec=BuildProfileActionService)
    service.capability_diagnostics.return_value = ()
    return service


@pytest.fixture
def window(tmp_path, text_document, store, actions):
    templates = default_build_profile_templates(tmp_path, Path("Scenes/Main.scene"))
    desktop, android, quest = (template.profile for template in templates)
    linux = replace(desktop.target, os="linux", backends=("opengl", "vulkan"))
    store.save_profiles((
        replace(desktop, name="alpha", target=linux),
        android,
        replace(quest, target=QuestOpenXRTarget("arm64-v8a", 32)),
    ))
    window = build_native_build_profiles_window(
        text_document, BuildProfilesController(store, templates, action_service=actions),
        viewport=lambda: Rect(0, 0, 1280, 720), request_render=Mock(),
    )
    try:
        assert window.show()
        text_document.layout_roots(window.viewport())
        yield window
    finally:
        window.close()


def test_native_build_profiles_projects_targets_actions_and_bounded_layout(window, text_document):
    assert window.root.stable_id == "editor.build-profiles"
    assert window.profile_model.row_count == 3
    assert tuple(window.profile_table.visible_range) == (0, 3)
    window.request_render.reset_mock()
    for index, label in enumerate(("Desktop", "Android", "Quest/OpenXR")):
        window.profile_table.select(index)
        assert window.target.selected_text == label
        desktop = label == "Desktop"
        assert all(row.visible == desktop for row in window.desktop_rows)
        assert all(row.visible != desktop for row in window.mobile_rows)
        expected = {Action.RUN} if desktop else {Action.INSTALL, Action.LAUNCH}
        enabled = {action for action, button in window.action_buttons.items() if button.widget.enabled}
        assert enabled == expected | {Action.BUILD, Action.DRY_RUN}
    assert window.mobile_ndk_api.value == 32
    assert "Quest/OpenXR" in window.deploy_summary.text
    window.request_render.assert_called()

    draw_list = DrawList()
    text_document.paint(PaintContext(draw_list))
    labels = {cmd.text for cmd in draw_list.commands if cmd.type == DrawCommandType.Text}
    assert {"alpha", "android", "quest-openxr"} <= labels


def test_native_build_profiles_edits_collection_saves_reverts_and_executes(
    window, store, actions, click_widget,
):
    window.name.text = "alpha-prod"
    assert window.controller.snapshot.dirty and window.save_button.widget.enabled
    click_widget(window.duplicate_button.widget)
    assert window.profile_model.row_count == 4 and window.name.text == "alpha-prod-copy"
    click_widget(window.delete_button.widget)
    assert window.profile_model.row_count == 3
    click_widget(window.add_buttons["android"].widget)
    assert window.profile_model.row_count == 4 and window.name.text == "android-2"
    assert [profile.name for profile in store.load_profiles()] == ["alpha", "android", "quest-openxr"]

    click_widget(window.save_button.widget)
    saved = store.load_profiles()
    assert [profile.name for profile in saved] == ["alpha-prod", "android", "android-2", "quest-openxr"]
    assert not window.controller.snapshot.dirty and not window.save_button.widget.enabled
    window.name.text = "draft"
    click_widget(window.revert_button.widget)
    assert window.name.text == "alpha-prod"
    assert tuple(entry.profile for entry in window.controller.snapshot.entries) == saved
    assert not window.revert_button.widget.enabled

    assert window.profile_table.select(2)
    click_widget(window.action_buttons[Action.INSTALL].widget)
    actions.execute.assert_called_once_with(Action.INSTALL, saved[2])


def test_native_profile_keeps_backend_priority_when_editing_another_field(window, store, tmp_path):
    settings = tmp_path / "project_settings" / "project.json"
    settings.write_text('{"build_output_dir":"Out/Apps"}', encoding="utf-8")
    window.name.text = "harbor"
    assert window.controller.snapshot.selected.profile.target.backends == ("opengl", "vulkan")
    assert "Output: Out/Apps/harbor" in window.output_summary.text
    window.backend_checks["opengl330"].checked = True
    assert window.controller.snapshot.selected.profile.target.backends == ("opengl", "vulkan", "opengl330")
    window.backend_checks["opengl"].checked = False
    assert window.controller.snapshot.selected.profile.target.backends == ("vulkan", "opengl330")
    window.save()
    saved = {profile.name: profile for profile in store.load_profiles()}
    assert saved["harbor"].target.backends == ("vulkan", "opengl330")


def test_native_build_profiles_surfaces_validation_and_tool_diagnostics(window, actions):
    window.name.text = "android"
    assert not window.save_button.widget.enabled
    assert "unique" in window.diagnostics.text

    window.name.text = "desktop-renamed"
    assert window.save_button.widget.enabled
    assert window.profile_table.select(1)
    unavailable = ProfileDiagnostic("tool.adb_missing", "tools.adb", "adb is unavailable")
    actions.capability_diagnostics.side_effect = (
        lambda action, _: (unavailable,) if action == Action.INSTALL else ()
    )
    window.refresh()
    assert not window.action_buttons[Action.INSTALL].widget.enabled
    assert window.action_buttons[Action.BUILD].widget.enabled
    assert "adb is unavailable" in window.toolchain_report.text

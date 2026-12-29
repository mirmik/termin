from dataclasses import replace
from pathlib import Path
from unittest.mock import Mock

import pytest

import termin.project_build as project_build
from termin.editor_core import project_build_controller
from termin.editor_core.build_profiles_model import BuildProfileAction as Action, BuildProfilesValidationError
from termin.editor_native.build_profile_composition import configure_native_build_profiles
from termin.editor_native.editor_session import EditorSessionStage
from termin.editor_native.settings_saved_dispatcher import SettingsSavedDispatcher
from termin.editor_native.shell import build_native_editor_shell
from termin.gui_native import EventResult, KeyCode, KeyEvent, KeyEventType, Rect
from termin.project_build import QuestOpenXRTarget, ToolchainContext


@pytest.fixture
def shell(text_document):
    return build_native_editor_shell(text_document)


@pytest.fixture
def save_scene():
    return Mock()


@pytest.fixture
def inspect_tools(tmp_path, monkeypatch):
    adb = tmp_path / "adb"
    adb.touch()
    inspect = Mock(return_value=Mock(context=ToolchainContext(adb=adb), diagnostics=()))
    monkeypatch.setattr(project_build_controller, "inspect_profile_capabilities", inspect)
    return inspect


@pytest.fixture
def window(build_templates, build_store, text_document, shell, save_scene, inspect_tools, request):
    desktop, android, quest = (template.profile for template in build_templates)
    linux = replace(desktop.target, os="linux", backends=("opengl", "vulkan"))
    build_store.save_profiles((
        replace(desktop, name="alpha", target=linux), android,
        replace(quest, target=QuestOpenXRTarget("arm64-v8a", 32)),
    ))
    stage = EditorSessionStage("project")
    request.addfinalizer(stage.close)
    _, window, commands = configure_native_build_profiles(
        project_file=desktop.project_root / "Project.terminproj", project_stage=stage,
        document=text_document, shell=shell, editor_viewport=lambda: Rect(0, 0, 1280, 720),
        scene_file_controller=Mock(save_scene=save_scene), settings_controller=Mock(),
        settings_saved=SettingsSavedDispatcher(), request_editor_render=Mock(), present_build_output=Mock(),
    )
    assert commands[shell.build_profiles_command]()
    text_document.layout_roots(window.viewport())
    return window


def test_target_selection_controls_available_actions_without_modifying_profiles(window, shell):
    assert tuple(window.profile_table.visible_range) == (0, 3)
    for index, label in enumerate(("Desktop", "Android", "Quest/OpenXR")):
        window.profile_table.select(index)
        assert window.target.selected_text == label
        desktop = label == "Desktop"
        assert all(row.visible == desktop for row in window.desktop_rows)
        assert all(row.visible != desktop for row in window.mobile_rows)
        enabled = {action for action, button in window.action_buttons.items() if button.widget.enabled}
        assert enabled == {Action.BUILD, Action.DRY_RUN, Action.RUN if desktop else Action.LAUNCH}
        assert shell.game_menu_model.command(shell.run_selected_profile_command).data.enabled == desktop
        assert not window.save_button.widget.enabled and not window.revert_button.widget.enabled
    assert window.mobile_ndk_api.value == 32 and "Quest/OpenXR" in window.deploy_summary.text


def test_save_preserves_draft_order_and_revert_reads_external_changes(window, build_store, click_widget):
    original = build_store.load_profiles()
    window.name.text = "alpha-prod"
    click_widget(window.duplicate_button.widget)
    assert window.name.text == "alpha-prod-copy" and window.profile_table.selected_indices == [1]
    click_widget(window.delete_button.widget)
    assert window.name.text == "android"
    click_widget(window.add_buttons["android"].widget)
    assert window.name.text == "android-2" and window.profile_table.selected_indices == [3]
    assert build_store.load_profiles() == original

    click_widget(window.save_button.widget)
    assert window.profile_table.selected_indices == [3] and window.name.text == "android-2"
    assert not window.save_button.widget.enabled and not window.revert_button.widget.enabled
    saved = build_store.load_profiles()
    assert [profile.name for profile in saved] == ["alpha-prod", "android", "android-2", "quest-openxr"]
    assert saved[1] == original[1] and saved[3] == original[2]

    window.name.text = "draft"
    build_store.save_profiles((replace(saved[0], name="external"),))
    click_widget(window.revert_button.widget)
    assert window.name.text == "external" and window.profile_model.row_count == 1
    assert not window.revert_button.widget.enabled


def test_editing_preserves_unfinished_lines_paths_and_backend_priority(window, build_store):
    settings = build_store.load_profiles()[0].project_root / "project_settings" / "project.json"
    settings.write_text('{"build_output_dir":"Out/Apps"}', encoding="utf-8")
    window.name.text = "harbor"
    assert "Output: Out/Apps/harbor" in window.output_summary.text
    key = KeyEvent()
    key.type = KeyEventType.Down
    for code in (KeyCode.End, KeyCode.Enter):
        key.key = code
        assert window.scenes.widget.dispatch_key_event(key) == EventResult.Handled
    window.scenes.text += "Scenes/Bridge.scene"
    window.output_dir.text = "dist/"
    window.output_dir.text += "harbor"
    window.backend_checks["opengl330"].checked = True
    assert window.controller.snapshot.selected.profile.target.backends == ("opengl", "vulkan", "opengl330")
    window.backend_checks["opengl"].checked = False
    window.save()
    saved = {profile.name: profile for profile in build_store.load_profiles()}["harbor"]
    assert saved.content.scenes == (Path("Scenes/Main.scene"), Path("Scenes/Bridge.scene"))
    assert saved.output_dir == Path("dist/harbor")
    assert saved.target.backends == ("vulkan", "opengl330")


def test_duplicate_blocks_save_but_an_unaffected_profile_can_run_diagnostics(window, inspect_tools, click_widget):
    window.name.text = "android"
    assert not window.save_button.widget.enabled and "unique" in window.diagnostics.text
    assert not any(button.widget.enabled for button in window.action_buttons.values())
    assert window.profile_table.select(2)
    inspect_tools.return_value.context.adb.unlink()
    window.refresh()
    assert not window.save_button.widget.enabled and window.action_buttons[Action.BUILD].widget.enabled
    assert "adb executable was not found" in window.toolchain_report.text
    with pytest.raises(BuildProfilesValidationError, match="adb"):
        window.controller.execute(Action.LAUNCH)
    click_widget(window.action_buttons[Action.DRY_RUN].widget)
    assert "Target: quest_openxr" in window.output_summary.text


def test_install_becomes_available_after_deferred_scene_save(
    window, shell, save_scene, build_store, inspect_tools, monkeypatch, click_widget,
):
    assert window.profile_table.select(1)
    window.name.text = "trial"
    profile = window.controller.snapshot.selected.profile
    apk = profile.project_root / "dist/trial/apk/Project-debug.apk"
    build = Mock()
    build.return_value.apk_path = apk
    build.return_value.diagnostics = ()
    monkeypatch.setattr(project_build, "build_profile_result", build)
    install = window.action_buttons[Action.INSTALL].widget
    command = shell.install_selected_profile_command
    click_widget(window.action_buttons[Action.BUILD].widget)
    build.assert_not_called()
    assert not install.enabled and not shell.game_menu_model.command(command).data.enabled

    apk.parent.mkdir(parents=True)
    apk.touch()
    save_scene.call_args.args[0](True)
    assert build.call_args.args == (profile,)
    assert install.enabled and shell.game_menu_model.command(command).data.enabled
    assert "trial" not in {saved.name for saved in build_store.load_profiles()}
    inspect_tools.reset_mock()
    build.call_args.kwargs["log_callback"]("streamed output")
    inspect_tools.assert_not_called()
    assert window.output_summary.text.endswith("streamed output")

from dataclasses import replace
from unittest.mock import Mock, call

from termin.base import Settings
from termin.editor_core.settings import EditorSettings
from termin.editor_core.settings_model import EditorSettingsController
from termin.editor_native.dialog_service import NativeDialogService
from termin.editor_native.settings_dialog import build_native_settings_dialog
from termin.gui_native import Rect


def test_native_settings_dialog_loads_applies_saves_reopens_and_releases(text_document, tmp_path):
    settings = EditorSettings(Settings(str(tmp_path / "settings.json"), True), migrate_legacy=False)
    settings.set_text_editor("/usr/bin/editor")
    settings.set_build_gradle("/opt/gradle/bin/gradle")
    controller = EditorSettingsController(settings)
    initial = controller.load()
    callbacks = Mock()
    ui = {"viewport": lambda: Rect(0, 0, 900, 600), "request_render": callbacks.render}
    dialog = build_native_settings_dialog(
        text_document, controller, dialog_service=NativeDialogService(text_document, **ui), **ui,
        apply_font_size=callbacks.font, apply_render_only_active_display=callbacks.display,
        on_saved=callbacks.saved,
    )

    assert dialog.show()
    assert dialog.tabs.page_count == 2
    assert dialog.tabs.page_title(1) == "Build Toolchain"
    dialog.tabs.selected_index = 1
    text_document.layout_roots(dialog.viewport())
    assert dialog.build_gradle.widget.stable_id == "editor.settings.build.gradle"
    assert dialog.build_android_home.widget.stable_id == "editor.settings.build.android-home"
    assert dialog.build_android_ndk_root.widget.stable_id == "editor.settings.build.android-ndk-root"
    assert dialog.build_java_home.widget.stable_id == "editor.settings.build.java-home"
    assert dialog.build_gradle.widget.bounds.height > 0
    assert dialog.build_adb.widget.bounds.y > dialog.build_gradle.widget.bounds.y
    assert dialog.snapshot() == initial
    dialog.text_editor.text = " /opt/code "
    dialog.slang_compiler.text = " /opt/slangc "
    dialog.build_sdk_root.text = " /opt/termin/sdk "
    dialog.build_android_home.text = " /opt/android/sdk "
    dialog.build_android_ndk_root.text = " /opt/android/ndk/27.2.12479018 "
    dialog.build_java_home.text = " /opt/jdk-17 "
    dialog.build_gradle.text = " /opt/gradle-8/bin/gradle "
    dialog.build_adb.text = " /opt/android/platform-tools/adb "
    dialog.font_size.value = 18.0
    dialog.font_size_small.value = 12.0
    dialog.mcp_enabled.checked = True
    dialog.vsync_enabled.checked = False
    dialog.fps_limit.value = 120
    dialog.render_only_active_display.checked = False
    dialog.apply_live()
    callbacks.font.assert_called_once_with(18.0)
    callbacks.display.assert_not_called()
    callbacks.saved.assert_not_called()
    assert controller.load() == initial

    assert dialog.dialog.activate("ok")
    expected = replace(
        initial, text_editor="/opt/code", slang_compiler="/opt/slangc", build_sdk_root="/opt/termin/sdk",
        build_android_home="/opt/android/sdk", build_android_ndk_root="/opt/android/ndk/27.2.12479018",
        build_java_home="/opt/jdk-17", build_gradle="/opt/gradle-8/bin/gradle",
        build_adb="/opt/android/platform-tools/adb", font_size=18, font_size_small=12,
        mcp_server_enabled=True, vsync_enabled=False, fps_limit=120, render_only_active_display=False,
    )
    assert controller.load() == expected
    callbacks.saved.assert_called_once_with(expected)
    assert callbacks.font.call_args_list == [call(18.0), call(18.0)]
    callbacks.display.assert_called_once_with(False)
    assert dialog.show()
    assert dialog.snapshot() == expected
    dialog.close()
    assert text_document.live_widget_count == 0
    callbacks.render.assert_called()

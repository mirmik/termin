import os
from dataclasses import replace
from pathlib import Path
from unittest.mock import Mock

import pytest
from termin.base import Settings

from termin.project_build import ToolchainContext
from termin.editor_core.settings import EditorSettings
from termin.editor_core.settings_model import EditorSettingsController, EditorSettingsSnapshot


def test_editor_settings_use_common_config_and_migrate_legacy_values_once(
    tmp_path,
) -> None:
    common_path = tmp_path / "termin/settings.json"
    legacy_path = tmp_path / "TerminEditor/settings.json"
    common = Settings(str(common_path), True)
    legacy = Settings(str(legacy_path), True)
    common.set(EditorSettings.KEY_FONT_SIZE, 20)
    legacy.set(EditorSettings.KEY_FONT_SIZE, 16)
    legacy.set(EditorSettings.KEY_TEXT_EDITOR, "/legacy/editor")
    legacy.set(EditorSettings.KEY_BUILD_GRADLE, "/legacy/gradle")

    settings = EditorSettings(common, legacy)

    assert settings.path == common_path
    assert settings.get_font_size() == 20
    assert settings.get_text_editor() == "/legacy/editor"
    assert settings.get_build_gradle() == "/legacy/gradle"
    assert common.get(EditorSettings.KEY_LEGACY_MIGRATION, False) is True

    legacy.set(EditorSettings.KEY_TEXT_EDITOR, "/changed/legacy/editor")
    reloaded = EditorSettings(
        Settings(str(common_path), True),
        Settings(str(legacy_path), True),
    )

    assert reloaded.get_text_editor() == "/legacy/editor"


@pytest.mark.skipif(os.name == "nt", reason="Linux XDG config path contract")
def test_editor_settings_default_to_lowercase_termin_config(
    tmp_path,
    monkeypatch,
) -> None:
    monkeypatch.setenv("XDG_CONFIG_HOME", str(tmp_path))

    settings = EditorSettings(migrate_legacy=False)

    assert settings.path == tmp_path / "termin/settings.json"


def test_editor_settings_controller_validates_normalizes_and_persists(tmp_path):
    path = tmp_path / "settings.json"

    def open_settings():
        return EditorSettings(Settings(str(path), True), migrate_legacy=False)

    settings = open_settings()
    settings.set_text_editor("/usr/bin/editor")
    settings.sync = Mock(wraps=settings.sync)
    controller = EditorSettingsController(settings)
    assert controller.load().text_editor == "/usr/bin/editor"

    expected = EditorSettingsSnapshot(
        text_editor="/opt/code",
        slang_compiler="/opt/slangc",
        build_sdk_root="/opt/termin/sdk",
        build_termin_root="/src/termin",
        build_android_sdk_root="/opt/termin/sdk/android",
        build_android_home="/opt/android/sdk",
        build_android_ndk_root="/opt/android/ndk/27.2.12479018",
        build_java_home="/opt/jdk-17",
        build_shader_compiler="/opt/termin/sdk/bin/termin_shaderc",
        build_fxc="",
        build_android_script="/src/termin/build-android-apk.sh",
        build_quest_openxr_script="",
        build_gradle="/opt/gradle-8/bin/gradle",
        build_adb="/opt/android/platform-tools/adb",
        font_size=18.0, font_size_small=12.0, mcp_server_enabled=True,
        vsync_enabled=False, fps_limit=144, render_only_active_display=False,
    )
    paths = {key: f" {value} " for key, value in vars(expected).items() if isinstance(value, str)}
    assert controller.save(replace(expected, **paths)) == expected
    reopened = EditorSettingsController(open_settings())
    assert reopened.load() == expected
    assert reopened.toolchain_context() == ToolchainContext(
        sdk_root=Path("/opt/termin/sdk"),
        termin_root=Path("/src/termin"),
        android_sdk_root=Path("/opt/termin/sdk/android"),
        android_home=Path("/opt/android/sdk"),
        android_ndk_root=Path("/opt/android/ndk/27.2.12479018"),
        java_home=Path("/opt/jdk-17"),
        shader_compiler=Path("/opt/termin/sdk/bin/termin_shaderc"),
        android_build_script=Path("/src/termin/build-android-apk.sh"),
        gradle=Path("/opt/gradle-8/bin/gradle"),
        adb=Path("/opt/android/platform-tools/adb"),
    )

    for changes, message in [({"font_size": 40.0}, "8..32"), ({"fps_limit": 60.5}, "FPS limit")]:
        with pytest.raises(ValueError, match=message):
            controller.save(replace(expected, text_editor="invalid", **changes))
        assert controller.load() == expected
    settings.sync.assert_called_once_with()

import os
from pathlib import Path
from unittest.mock import Mock

import pytest

from termin.project_build import android_build, quest_openxr_build
from termin.project_build.runtime_package_exporter import RuntimePackageExportDiagnostic

from desktop_runtime_packager_test_support import full_runtime_package_exporter, write_json, write_project


def _write_apk_builder(root: Path, gradle_dir: str, application_id: str) -> Path:
    output = root / "build" / gradle_dir / "app/outputs/apk/debug"
    metadata = output / "output-metadata.json"
    template = output / "expected.json"
    write_json(template, {"applicationId": application_id, "elements": [{"outputFile": "product.apk"}]})
    (output / "product.apk").write_bytes(application_id.encode("ascii"))

    # Publish fresh Gradle metadata only when the build script is actually run.
    if os.name == "nt":
        script = root / "build-apk.ps1"
        script.write_text(
            "$ErrorActionPreference = 'Stop'\n"
            f"Copy-Item -LiteralPath '{template}' -Destination '{metadata}'\n"
            "$args | ForEach-Object { Write-Output \"arg=$_\" }\n",
            encoding="utf-8",
        )
    else:
        script = root / "build-apk.sh"
        script.write_text(
            f"#!/bin/sh\nset -e\ncp '{template}' '{metadata}'\nprintf 'arg=%s\\n' \"$@\"\n",
            encoding="utf-8",
        )
    script.chmod(0o755)
    return script


@full_runtime_package_exporter
@pytest.mark.parametrize(
    ("target", "apk_name", "activity"),
    [
        ("android", "Game-debug.apk", "org.termin.android.TerminActivity"),
        ("quest_openxr", "Game-quest-openxr-debug.apk", "android.app.NativeActivity"),
    ],
    ids=["android", "quest"],
)
def test_build_android_project_exports_package_and_copies_apk(
    tmp_path: Path, monkeypatch, fake_shader_compiler: Path, target: str, apk_name: str, activity: str,
) -> None:
    project = write_project(tmp_path)
    write_json(project / "Game.terminproj", {"version": 1, "name": "Game"})
    application = {"id": "com.example.game", "label": "Example Game", "version_code": 17, "version_name": "1.7.0"}
    write_json(project / "project_settings/project.json", {"application": application})

    root = tmp_path / "termin-root"
    sdk = root / "sdk/android/arm64-v8a"
    (sdk / "lib").mkdir(parents=True)
    if target == "quest_openxr":
        module = quest_openxr_build
        build = module.build_quest_openxr_project
        gradle_dir = "android-gradle-openxr"
        config = sdk / "lib/cmake/termin_openxr/termin_openxrConfig.cmake"
        config.parent.mkdir(parents=True)
        config.touch()
        write_json(sdk / "share/termin/android-capabilities.json", {
            "version": 1, "abi": "arm64-v8a", "openxr_headers": True, "openxr_loader": True, "vulkan": True,
        })
    else:
        module = android_build
        build = module.build_android_project
        gradle_dir = "android-gradle"

    gradle = tmp_path / "fake-gradle"
    gradle.touch()
    gradle.chmod(0o755)
    warning = RuntimePackageExportDiagnostic("warning", "manifest.json", "synthetic validator diagnostic")
    validate = Mock(return_value=[warning])
    monkeypatch.setattr(module, "validate_runtime_package", validate)
    result = build(
        project_root=project, entry_scene="Main.scene", termin_root=root, gradle=gradle,
        build_script=_write_apk_builder(root, gradle_dir, application["id"]),
        shader_compiler=fake_shader_compiler,
    )

    validate.assert_called_once_with(result.package_result.package_dir)
    assert warning in result.diagnostics
    assert result.package_result.manifest_path.is_file()
    assert result.apk_path == project / "dist" / target / "Game/apk" / apk_name
    assert result.apk_path.read_bytes() == application["id"].encode("ascii")
    assert result.launch_activity == activity
    assert (result.application_id, result.application_label) == (application["id"], application["label"])
    assert (result.version_code, result.version_name) == (application["version_code"], application["version_name"])

    # Check the arguments received by the script, including boundaries around the label with a space.
    lines = result.log_path.read_text(encoding="utf-8").splitlines()
    args = [line.removeprefix("arg=") for line in lines if line.startswith("arg=")]
    for flag, value in {
        "--assets-dir": result.package_result.package_dir,
        "--sdk-root": root / "sdk/android",
        "--variant": "debug",
        "--application-id": application["id"],
        "--app-label": application["label"],
        "--version-code": application["version_code"],
        "--version-name": application["version_name"],
    }.items():
        assert args[args.index(flag) + 1] == str(value)

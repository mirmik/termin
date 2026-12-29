import os
from pathlib import Path

from termin.project_build import android_build, quest_openxr_build
from termin.project_build.runtime_package_exporter import RuntimePackageExportDiagnostic

from desktop_runtime_packager_test_support import (
    full_runtime_package_exporter,
    write_json as _write_json,
)


@full_runtime_package_exporter
def test_build_android_project_exports_package_and_copies_apk(
    tmp_path: Path, monkeypatch, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "AndroidGame"
    project.mkdir()
    _write_json(project / "AndroidGame.terminproj", {"version": 1, "name": "AndroidGame"})
    _write_json(project / "Main.scene", {"uuid": "root-scene", "entities": []})
    _write_json(
        project / "project_settings" / "project.json",
        {
            "application": {
                "id": "com.example.androidgame",
                "label": "Android Game",
                "version_code": 17,
                "version_name": "1.7.0",
            }
        },
    )

    termin_root = tmp_path / "termin-root"
    apk_source = termin_root / "build" / "android-gradle" / "app" / "outputs" / "apk" / "debug" / "android-game.apk"
    apk_metadata = apk_source.parent / "output-metadata.json"
    (termin_root / "sdk" / "android" / "arm64-v8a" / "lib").mkdir(parents=True)
    build_script = termin_root / (
        "scripts/build/android-apk.ps1" if os.name == "nt" else "scripts/build/android-apk.sh"
    )
    build_script.parent.mkdir(parents=True, exist_ok=True)
    if os.name == "nt":
        build_script.write_text(
            "$ErrorActionPreference = 'Stop'\n"
            f"New-Item -ItemType Directory -Force -Path '{apk_source.parent}' | Out-Null\n"
            f"[IO.File]::WriteAllBytes('{apk_source}', [Text.Encoding]::ASCII.GetBytes('APK'))\n"
            f"@{{applicationId='com.example.androidgame';elements=@(@{{outputFile='android-game.apk'}})}} "
            f"| ConvertTo-Json -Depth 4 | Set-Content -LiteralPath '{apk_metadata}' -Encoding utf8\n"
            "Write-Output ($args -join ' ')\n",
            encoding="utf-8",
        )
    else:
        build_script.write_text(
            "#!/bin/sh\n"
            "set -e\n"
            f"mkdir -p '{apk_source.parent}'\n"
            f"printf APK > '{apk_source}'\n"
            f"printf '%s' '{{\"applicationId\":\"com.example.androidgame\",\"elements\":[{{\"outputFile\":\"android-game.apk\"}}]}}' > '{apk_metadata}'\n"
            "printf '%s\\n' \"$@\"\n",
            encoding="utf-8",
        )
    build_script.chmod(0o755)
    fake_gradle = tmp_path / "fake-gradle"
    fake_gradle.write_text("# fake gradle\n", encoding="utf-8")
    fake_gradle.chmod(0o755)

    validation_diagnostic = RuntimePackageExportDiagnostic(
        "warning",
        "manifest.json",
        "synthetic validator diagnostic",
    )
    validated_package_dirs: list[Path] = []

    def fake_validate_runtime_package(package_dir: Path) -> list[RuntimePackageExportDiagnostic]:
        validated_package_dirs.append(package_dir)
        return [validation_diagnostic]

    monkeypatch.setattr(android_build, "validate_runtime_package", fake_validate_runtime_package)

    result = android_build.build_android_project(
        project_root=project,
        entry_scene="Main.scene",
        termin_root=termin_root,
        build_script=build_script,
        gradle=fake_gradle,
        shader_compiler=fake_shader_compiler,
    )

    assert result.apk_path == project / "dist" / "android" / "AndroidGame" / "apk" / "AndroidGame-debug.apk"
    assert result.apk_path.read_bytes() == b"APK"
    assert result.application_id == "com.example.androidgame"
    assert result.application_label == "Android Game"
    assert result.version_code == 17
    assert result.version_name == "1.7.0"
    assert result.launch_activity == "org.termin.android.TerminActivity"
    assert result.package_result.manifest_path.exists()
    log_text = result.log_path.read_text(encoding="utf-8")
    assert "--assets-dir" in log_text
    assert str(result.package_result.package_dir) in log_text
    assert "--sdk-root" in log_text
    assert str(termin_root / "sdk" / "android") in log_text
    assert "--application-id" in log_text
    assert "com.example.androidgame" in log_text
    assert "--app-label" in log_text
    assert "Android Game" in log_text
    assert "--version-code 17" in log_text
    assert "--version-name 1.7.0" in log_text
    assert "--variant debug" in log_text
    assert validated_package_dirs == [result.package_result.package_dir]
    assert validation_diagnostic in result.diagnostics


@full_runtime_package_exporter
def test_build_quest_openxr_project_exports_package_and_copies_apk(
    tmp_path: Path, monkeypatch, fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "QuestGame"
    project.mkdir()
    _write_json(project / "QuestGame.terminproj", {"version": 1, "name": "QuestGame"})
    _write_json(project / "Main.scene", {"uuid": "root-scene", "entities": []})
    _write_json(
        project / "project_settings" / "project.json",
        {
            "application": {
                "id": "com.example.questgame",
                "label": "Quest Game",
                "version_code": 23,
                "version_name": "2.3.0",
            }
        },
    )

    termin_root = tmp_path / "termin-root"
    apk_source = (
        termin_root
        / "build"
        / "android-gradle-openxr"
        / "app"
        / "outputs"
        / "apk"
        / "debug"
        / "quest-game.apk"
    )
    apk_metadata = apk_source.parent / "output-metadata.json"
    sdk_config = (
        termin_root
        / "sdk"
        / "android"
        / "arm64-v8a"
        / "lib"
        / "cmake"
        / "termin_openxr"
        / "termin_openxrConfig.cmake"
    )
    sdk_config.parent.mkdir(parents=True)
    sdk_config.write_text("# fake OpenXR CMake package\n", encoding="utf-8")
    sdk_capabilities = (
        termin_root
        / "sdk/android/arm64-v8a/share/termin/android-capabilities.json"
    )
    _write_json(
        sdk_capabilities,
        {
            "version": 1,
            "abi": "arm64-v8a",
            "openxr_headers": True,
            "openxr_loader": True,
            "vulkan": True,
        },
    )

    build_script = termin_root / (
        "scripts/build/quest-openxr-apk.ps1"
        if os.name == "nt"
        else "scripts/build/quest-openxr-apk.sh"
    )
    build_script.parent.mkdir(parents=True, exist_ok=True)
    if os.name == "nt":
        build_script.write_text(
            "$ErrorActionPreference = 'Stop'\n"
            f"New-Item -ItemType Directory -Force -Path '{apk_source.parent}' | Out-Null\n"
            f"[IO.File]::WriteAllBytes('{apk_source}', [Text.Encoding]::ASCII.GetBytes('QUESTAPK'))\n"
            f"@{{applicationId='com.example.questgame';elements=@(@{{outputFile='quest-game.apk'}})}} "
            f"| ConvertTo-Json -Depth 4 | Set-Content -LiteralPath '{apk_metadata}' -Encoding utf8\n"
            "Write-Output ($args -join ' ')\n",
            encoding="utf-8",
        )
    else:
        build_script.write_text(
            "#!/bin/sh\n"
            "set -e\n"
            f"mkdir -p '{apk_source.parent}'\n"
            f"printf QUESTAPK > '{apk_source}'\n"
            f"printf '%s' '{{\"applicationId\":\"com.example.questgame\",\"elements\":[{{\"outputFile\":\"quest-game.apk\"}}]}}' > '{apk_metadata}'\n"
            "printf '%s\\n' \"$@\"\n",
            encoding="utf-8",
        )
    build_script.chmod(0o755)
    fake_gradle = tmp_path / "fake-gradle"
    fake_gradle.write_text("# fake gradle\n", encoding="utf-8")
    fake_gradle.chmod(0o755)

    validation_diagnostic = RuntimePackageExportDiagnostic(
        "warning",
        "manifest.json",
        "synthetic quest validator diagnostic",
    )
    validated_package_dirs: list[Path] = []

    def fake_validate_runtime_package(package_dir: Path) -> list[RuntimePackageExportDiagnostic]:
        validated_package_dirs.append(package_dir)
        return [validation_diagnostic]

    monkeypatch.setattr(quest_openxr_build, "validate_runtime_package", fake_validate_runtime_package)

    result = quest_openxr_build.build_quest_openxr_project(
        project_root=project,
        entry_scene="Main.scene",
        termin_root=termin_root,
        build_script=build_script,
        gradle=fake_gradle,
        shader_compiler=fake_shader_compiler,
    )

    assert result.apk_path == project / "dist" / "quest_openxr" / "QuestGame" / "apk" / "QuestGame-quest-openxr-debug.apk"
    assert result.apk_path.read_bytes() == b"QUESTAPK"
    assert result.application_id == "com.example.questgame"
    assert result.application_label == "Quest Game"
    assert result.version_code == 23
    assert result.version_name == "2.3.0"
    assert result.launch_activity == "android.app.NativeActivity"
    assert result.package_result.manifest_path.exists()
    log_text = result.log_path.read_text(encoding="utf-8")
    assert "--assets-dir" in log_text
    assert str(result.package_result.package_dir) in log_text
    assert "--sdk-root" in log_text
    assert str(termin_root / "sdk" / "android") in log_text
    assert "--variant debug" in log_text
    assert "--application-id com.example.questgame" in log_text
    assert "--app-label Quest Game" in log_text
    assert "--version-code 23" in log_text
    assert "--version-name 2.3.0" in log_text
    assert validated_package_dirs == [result.package_result.package_dir]
    assert validation_diagnostic in result.diagnostics

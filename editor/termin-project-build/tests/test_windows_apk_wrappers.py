from __future__ import annotations

import os
import json
from pathlib import Path
import shutil
import subprocess

import pytest


pytestmark = pytest.mark.skipif(os.name != "nt", reason="Windows PowerShell wrapper smoke")


def _copy_wrappers(tmp_path: Path) -> Path:
    repository_root = Path(__file__).resolve().parents[3]
    termin_root = tmp_path / "termin"
    (termin_root / "scripts/build").mkdir(parents=True)
    (termin_root / "build-system").mkdir()
    for name in ("android-apk.ps1", "quest-openxr-apk.ps1"):
        shutil.copy2(repository_root / "scripts/build" / name, termin_root / "scripts/build" / name)
    shutil.copy2(
        repository_root / "build-system/android-apk-wrapper.ps1",
        termin_root / "build-system/android-apk-wrapper.ps1",
    )
    (termin_root / "platform/termin-android/platform").mkdir(parents=True)
    (termin_root / "platform/termin-openxr/platform").mkdir(parents=True)
    return termin_root


def _write_fake_gradle(tmp_path: Path) -> tuple[Path, Path]:
    log_path = tmp_path / "gradle-arguments.txt"
    gradle = tmp_path / "fake-gradle.cmd"
    gradle.write_text(
        "@echo off\n"
        'if "%~1"=="--version" (\n'
        "  echo Gradle 8.11\n"
        "  exit /b 0\n"
        ")\n"
        'echo %*>>"%FAKE_GRADLE_LOG%"\n',
        encoding="utf-8",
    )
    return gradle, log_path


def _write_fake_host_python(tmp_path: Path) -> Path:
    host_python = tmp_path / "fake-host-python.cmd"
    host_python.write_text(
        "@echo off\n"
        "setlocal\n"
        'set "source="\n'
        'set "output="\n'
        ":parse\n"
        'if "%~1"=="" goto prepare\n'
        'if "%~1"=="--source" set "source=%~2"\n'
        'if "%~1"=="--output" set "output=%~2"\n'
        "shift\n"
        "goto parse\n"
        ":prepare\n"
        'if not defined source exit /b 2\n'
        'if not defined output exit /b 3\n'
        'xcopy "%source%" "%output%\\" /E /I /Q /Y >nul\n'
        "exit /b %errorlevel%\n",
        encoding="utf-8",
    )
    return host_python


@pytest.mark.parametrize(
    ("wrapper_name", "expected_task", "product_args"),
    [
        ("build-android-apk.ps1", "assembleDebug", ()),
        (
            "build-quest-openxr-apk.ps1",
            "assembleDebug",
            ("--application-id", "org.example.quest"),
        ),
    ],
)
def test_checked_in_windows_wrapper_reaches_gradle(
    tmp_path: Path,
    wrapper_name: str,
    expected_task: str,
    product_args: tuple[str, ...],
) -> None:
    termin_root = _copy_wrappers(tmp_path)
    gradle, log_path = _write_fake_gradle(tmp_path)
    sdk_root = termin_root / "sdk/android"
    openxr_config = (
        sdk_root
        / "arm64-v8a/lib/cmake/termin_openxr/termin_openxrConfig.cmake"
    )
    openxr_config.parent.mkdir(parents=True)
    openxr_config.write_text("# fake package\n", encoding="utf-8")
    assets_dir = tmp_path / "runtime package"
    assets_dir.mkdir()
    (assets_dir / "manifest.json").write_text("{}\n", encoding="utf-8")
    env = os.environ.copy()
    android_home = tmp_path / "android-sdk"
    (android_home / "platforms").mkdir(parents=True)
    env["ANDROID_HOME"] = str(android_home)
    env.pop("ANDROID_SDK_ROOT", None)
    env["FAKE_GRADLE_LOG"] = str(log_path)
    env["TERMIN_HOST_PYTHON"] = str(_write_fake_host_python(tmp_path))

    result = subprocess.run(
        [
            "pwsh",
            "-NoProfile",
            "-File",
            str(termin_root / "scripts/build" / wrapper_name.replace("build-", "")),
            "--assets-dir",
            os.path.relpath(assets_dir, termin_root),
            "--sdk-root",
            str(sdk_root),
            "--abi",
            "arm64-v8a",
            "--platform",
            "android-26",
            "--gradle",
            str(gradle),
            "--variant",
            "debug",
            *product_args,
        ],
        cwd=termin_root,
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=30,
    )

    assert result.returncode == 0, result.stderr
    gradle_arguments = log_path.read_text(encoding="utf-8")
    assert expected_task in gradle_arguments
    assert f"-PterminAndroidSdkRoot={sdk_root}" in gradle_arguments
    assert "-PterminAndroidAbi=arm64-v8a" in gradle_arguments
    assert "-PterminAndroidPlatform=android-26" in gradle_arguments
    if wrapper_name == "build-android-apk.ps1":
        prepared_assets = termin_root / "build/android-gradle/runtime-assets"
        assert str(prepared_assets) in gradle_arguments
        assert (prepared_assets / "manifest.json").is_file()
    else:
        assert str(assets_dir) in gradle_arguments


def test_windows_quest_requires_explicit_assets_before_gradle(tmp_path: Path) -> None:
    termin_root = _copy_wrappers(tmp_path)
    gradle, log_path = _write_fake_gradle(tmp_path)
    android_home = tmp_path / "android-sdk"
    (android_home / "platforms").mkdir(parents=True)
    env = os.environ.copy()
    env.pop("TERMIN_OPENXR_ASSETS_DIR", None)
    env.pop("ANDROID_SDK_ROOT", None)
    env["ANDROID_HOME"] = str(android_home)
    env["FAKE_GRADLE_LOG"] = str(log_path)
    result = subprocess.run(
        [
            "pwsh", "-NoProfile", "-File", str(termin_root / "scripts/build/quest-openxr-apk.ps1"),
            "--application-id", "org.example.quest", "--gradle", str(gradle),
        ],
        cwd=termin_root, env=env, capture_output=True, text=True, timeout=30,
    )
    assert result.returncode != 0
    assert "Quest/OpenXR requires --assets-dir" in result.stderr
    assert not log_path.exists()


def test_windows_release_wrapper_rejects_missing_signing_before_gradle(
    tmp_path: Path,
) -> None:
    termin_root = _copy_wrappers(tmp_path)
    gradle, log_path = _write_fake_gradle(tmp_path)
    env = os.environ.copy()
    android_home = tmp_path / "android-sdk"
    (android_home / "platforms").mkdir(parents=True)
    env["ANDROID_HOME"] = str(android_home)
    env.pop("ANDROID_SDK_ROOT", None)
    env["FAKE_GRADLE_LOG"] = str(log_path)
    for name in (
        "TERMIN_ANDROID_SIGNING_KEYSTORE",
        "TERMIN_ANDROID_SIGNING_KEY_ALIAS",
        "TERMIN_ANDROID_SIGNING_STORE_PASSWORD",
        "TERMIN_ANDROID_SIGNING_KEY_PASSWORD",
    ):
        env.pop(name, None)

    result = subprocess.run(
        [
            "pwsh",
            "-NoProfile",
            "-File",
            str(termin_root / "scripts/build/android-apk.ps1"),
            "--gradle",
            str(gradle),
            "--variant",
            "release",
        ],
        cwd=termin_root,
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=30,
    )

    assert result.returncode != 0
    assert "release builds require signing configuration" in result.stderr
    assert not log_path.exists()


def test_windows_wrapper_reads_shared_toolchain_settings(tmp_path: Path) -> None:
    termin_root = _copy_wrappers(tmp_path)
    gradle, log_path = _write_fake_gradle(tmp_path)
    android_home = tmp_path / "android-sdk"
    (android_home / "platforms").mkdir(parents=True)
    ndk_root = android_home / "ndk/27.2.12479018"
    (ndk_root / "build/cmake").mkdir(parents=True)
    (ndk_root / "build/cmake/android.toolchain.cmake").write_text("# fake\n", encoding="utf-8")
    java_home = tmp_path / "jdk"
    java_executable = java_home / "bin/java.exe"
    java_executable.parent.mkdir(parents=True, exist_ok=True)
    java_executable.write_text("@exit /b 0\n", encoding="utf-8")
    sdk_root = termin_root / "sdk/android"
    sdk_root.mkdir(parents=True)
    assets_dir = tmp_path / "assets"
    assets_dir.mkdir()
    (assets_dir / "manifest.json").write_text("{}\n", encoding="utf-8")
    appdata = tmp_path / "appdata"
    settings = appdata / "termin/settings.json"
    settings.parent.mkdir(parents=True)
    settings.write_text(
        json.dumps(
            {
                "Build": {
                    "androidSdkRoot": str(sdk_root),
                    "androidHome": str(android_home),
                    "androidNdkRoot": str(ndk_root),
                    "javaHome": str(java_home),
                    "gradle": str(gradle),
                }
            }
        ),
        encoding="utf-8",
    )
    env = os.environ.copy()
    for name in (
        "ANDROID_HOME",
        "ANDROID_SDK_ROOT",
        "ANDROID_NDK_HOME",
        "ANDROID_NDK_ROOT",
        "JAVA_HOME",
        "GRADLE_BIN",
        "TERMIN_ANDROID_SDK_ROOT",
    ):
        env.pop(name, None)
    env["APPDATA"] = str(appdata)
    env["FAKE_GRADLE_LOG"] = str(log_path)
    env["TERMIN_HOST_PYTHON"] = str(_write_fake_host_python(tmp_path))

    result = subprocess.run(
        [
            "pwsh",
            "-NoProfile",
            "-File",
            str(termin_root / "scripts/build/android-apk.ps1"),
            "--assets-dir",
            str(assets_dir),
        ],
        cwd=termin_root,
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=30,
    )

    assert result.returncode == 0, result.stderr
    arguments = log_path.read_text(encoding="utf-8")
    assert f"-PterminAndroidSdkRoot={sdk_root}" in arguments
    assert f"-PterminAndroidNdkRoot={ndk_root}" in arguments

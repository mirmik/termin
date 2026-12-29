from __future__ import annotations

import os
import re
from pathlib import Path

import yaml


REPO_ROOT = Path(__file__).resolve().parents[3]


def test_taskfile_is_the_cross_platform_public_command_interface() -> None:
    root = yaml.safe_load((REPO_ROOT / "Taskfile.yml").read_text(encoding="utf-8"))
    included = {REPO_ROOT / include["taskfile"] for include in root["includes"].values()}
    assert included == set((REPO_ROOT / "taskfiles").glob("*.yml"))
    tasks = {}
    for path in included:
        tasks.update(yaml.safe_load(path.read_text(encoding="utf-8"))["tasks"])

    assert {"build:android", "build:web", "smoke", "docs:build", "docs:serve", "package:graphics:nuget"} <= tasks.keys()
    for name, launcher in {
        "build": "build/sdk",
        "build:bindings": "build/bindings",
        "build:cpp": "build/cpp",
        "test": "test/all",
        "test:cpp": "test/cpp",
        "test:python": "test/python",
        "test:python:setup": "test/setup-python-env",
        "package:graphics:python": "build/graphics-python.sh",
        "package:graphics:python:manylinux": "build/graphics-python-manylinux.sh",
        "publish:graphics:python": "publish/graphics-python.sh",
        "package:graphics:nuget:installed": "build/graphics-nuget.ps1",
        "test:graphics:nuget": "test/graphics-nuget.ps1",
        "publish:graphics:nuget": "publish/graphics-nuget.ps1",
    }.items():
        commands = tasks[name]["cmds"]
        for suffix in ("",) if Path(launcher).suffix else (".sh", ".ps1"):
            script = f"scripts/{launcher}{suffix}"
            assert any(script in cmd for cmd in commands if isinstance(cmd, str)), name
            assert (REPO_ROOT / script).is_file()
    assert not [path for path in REPO_ROOT.iterdir() if path.is_file() and path.suffix in {".sh", ".ps1"}]


def test_graphics_nuget_launcher_uses_sdk_python_without_handling_credentials():
    script = (REPO_ROOT / "scripts/publish/graphics-nuget.ps1").read_text(encoding="utf-8")
    assert "& $SdkPython" in script
    assert "sys.path.insert(0, sys.argv.pop(1))" in script
    assert "NUGET_API_KEY" not in script


def test_relocatable_python_wheels_do_not_require_embedded_libpython() -> None:
    bindings = (REPO_ROOT / "scripts/build/bindings.sh").read_text(encoding="utf-8")
    assert '"${TERMIN_RELOCATABLE_PYTHON_WHEELS:-OFF}" != "ON"' in bindings
    assert "publish_python_args+=(--modules-only)" in bindings

    root_cmake = (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    python_policy = (REPO_ROOT / "cmake/TerminPython.cmake").read_text(encoding="utf-8")
    core_cmake = (REPO_ROOT / "core/CMakeLists.txt").read_text(encoding="utf-8")
    inspect_cmake = (REPO_ROOT / "core/termin-inspect/CMakeLists.txt").read_text(encoding="utf-8")

    assert "termin_require_canonical_python(Interpreter Development.Module)" in root_cmake
    assert "NOT TERMIN_RELOCATABLE_PYTHON_WHEELS" in python_policy
    assert "if(NOT TERMIN_RELOCATABLE_PYTHON_WHEELS)" in core_cmake
    assert "PRIVATE\n            Python::Module" in inspect_cmake

    for district in ("core", "graphics"):
        for path in (REPO_ROOT / district).rglob("CMakeLists.txt"):
            if {"termin-python-host", "termin-inspect"}.intersection(path.parts):
                continue
            text = path.read_text(encoding="utf-8")
            if "find_package(Python" in text:
                assert "COMPONENTS Interpreter Development REQUIRED" not in text, path


def test_windows_sdk_wrapper_resolves_profiled_output_from_canonical_manifest() -> None:
    windows_script = (REPO_ROOT / "scripts" / "build" / "sdk.ps1").read_text(
        encoding="utf-8"
    )

    assert '"build-system\\sdk-profiles.json"' in windows_script
    assert "Where-Object { $_.id -eq $sdkProfile }" in windows_script
    assert "Join-Path $ScriptDir $profile.sdk_prefix" in windows_script
    assert 'Join-Path $ScriptDir "sdk"' not in windows_script


def test_native_test_graph_has_no_cached_derived_toggles() -> None:
    allowed = {
        "TERMIN_BUILD_TESTS", "TERMIN_BUILD_TGFX2_TESTS", "TERMIN_BUILD_WINDOW_TESTS",
        "TERMIN_CSHARP_BUILD_TESTS",
    }
    # Prune generated and third-party trees before descending into them.
    excluded = {".git", "build", "dist", "sdk", "sdk-core", "sdk-graphics", "_site", "termin-thirdparty"}
    for directory, subdirs, files in os.walk(REPO_ROOT):
        if directory == str(REPO_ROOT):
            subdirs[:] = [d for d in subdirs if d not in excluded and not d.startswith(".termin-docs-build-")]
        if "CMakeLists.txt" not in files:
            continue
        path = Path(directory) / "CMakeLists.txt"
        options = set(re.findall(r"option\(\s*(\w+)", path.read_text(encoding="utf-8")))
        assert {name for name in options if "TEST" in name} <= allowed, path
        assert not options.intersection({"USE_SYSTEM_SDL2", "TERMIN_GUI_NATIVE_BUILD_WINDOW_INTEGRATION"}), path


def test_web_toolchain_uses_a_shared_versioned_cache() -> None:
    setup = (REPO_ROOT / "scripts/build/setup-web-toolchain.sh").read_text(
        encoding="utf-8"
    )
    web_build = (REPO_ROOT / "scripts/build/web.sh").read_text(encoding="utf-8")

    assert "XDG_CACHE_HOME" in setup
    assert "termin/toolchains/emscripten/$version/emsdk" in setup
    assert "TERMIN_EMSDK_DIR" in setup
    assert 'flock 9' in setup
    assert 'setup-web-toolchain.sh\" --print-path' in web_build
    assert '[[ ! -x "$emcmake" || ! -x "$emcc" ]]' in web_build

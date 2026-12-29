from __future__ import annotations

import json
import os
import subprocess
from pathlib import Path

import pytest

from termin_build.artifact_resolution import (
    ArtifactResolutionError,
    resolve_sdk_shader_compiler,
    resolve_shader_compiler,
)


REPO = Path(__file__).resolve().parents[3]


@pytest.mark.parametrize("cache, configuration, platform, path", [
    ("CMAKE_BUILD_TYPE:STRING=Release", "Release", "linux", "bin/termin_shaderc"),
    ("CMAKE_CONFIGURATION_TYPES:STRING=Debug;Release", "Debug", "windows", "bin/Debug/termin_shaderc.exe"),
], ids=["linux-single-config", "windows-multi-config"])
def test_shader_compiler_uses_active_graph(tmp_path: Path, cache, configuration, platform, path) -> None:
    (tmp_path / "CMakeCache.txt").write_text(cache, encoding="utf-8")
    compiler = tmp_path / path
    compiler.parent.mkdir(parents=True)
    compiler.touch()
    assert resolve_shader_compiler(tmp_path, configuration, platform) == compiler


def test_resolver_does_not_fall_back_to_unrelated_layout(tmp_path: Path) -> None:
    (tmp_path / "CMakeCache.txt").write_text("CMAKE_CONFIGURATION_TYPES:STRING=Debug;Release\n")
    (tmp_path / "bin").mkdir()
    (tmp_path / "bin/termin_shaderc.exe").touch()
    with pytest.raises(ArtifactResolutionError, match=r"bin[/\\]Release[/\\]termin_shaderc\.exe"):
        resolve_shader_compiler(tmp_path, "Release", "windows")


def _sdk_with_shader_compiler(tmp_path: Path, relative: str) -> Path:
    sdk = tmp_path / "sdk"
    sdk.mkdir()
    (sdk / "termin-sdk-capabilities.json").write_text(
        json.dumps({"version": 1, "tools": {"termin_shaderc": relative}}), encoding="utf-8",
    )
    compiler = sdk / relative
    compiler.parent.mkdir(parents=True, exist_ok=True)
    compiler.touch()
    return sdk


def test_sdk_shader_compiler_uses_declared_location(tmp_path: Path) -> None:
    sdk = _sdk_with_shader_compiler(tmp_path, "tools/termin_shaderc")
    assert resolve_sdk_shader_compiler(sdk, "linux") == sdk / "tools/termin_shaderc"


@pytest.mark.parametrize("relative, platform, error", [
    ("../termin_shaderc", "linux", "escapes the SDK root"),
    ("bin/termin_shaderc", "windows", "wrong executable name"),
])
def test_invalid_sdk_shader_compiler(tmp_path: Path, relative, platform, error) -> None:
    sdk = _sdk_with_shader_compiler(tmp_path, relative)
    with pytest.raises(ArtifactResolutionError, match=error):
        resolve_sdk_shader_compiler(sdk, platform)


@pytest.mark.parametrize("suffix, override_guard", [
    ("sh", 'if [[ -z "${TERMIN_SHADERC:-}" ]]'),
    ("ps1", "if (-not $env:TERMIN_SHADERC)"),
], ids=["bash", "powershell"])
def test_python_runners_resolve_sdk_tools_and_inherit_capabilities(suffix, override_guard) -> None:
    central = (REPO / f"scripts/test/all.{suffix}").read_text(encoding="utf-8")
    python = (REPO / f"scripts/test/python.{suffix}").read_text(encoding="utf-8")
    assert "sdk-shader-compiler" in python
    assert override_guard in python
    assert "TERMIN_SHADERC" not in central
    assert "sdk-shader-compiler" not in central
    assert "TERMIN_PYTHON_OVERLAY" in python
    assert "--no-sdl" in central
    assert "TERMIN_TEST_CAPABILITIES" in central
    assert "TERMIN_TEST_CAPABILITIES" in python
    assert "--capability" in python


def test_downloaded_sdk_layout_is_resolved_by_its_bundled_python() -> None:
    actions = REPO / ".github/actions"
    layout = (actions / "resolve-sdk-python/action.yml").read_text(encoding="utf-8")
    package = (actions / "prepare-sdk-package-python/action.yml").read_text(encoding="utf-8")
    workflow = (REPO / ".github/workflows/ci.yml").read_text(encoding="utf-8")

    assert '"$GITHUB_WORKSPACE/sdk/bin/termin_python" -I' in layout
    assert "PYTHONPATH=" not in layout
    assert "prepare-python-toolchain" in package
    assert "build/python-runtime/build-env/bin/python" in package
    assert "PYTHON_BIN=$package_python" in package
    install = "task install:packages"
    jobs = [job for job in workflow.split("steps:") if "path: sdk/" in job and install in job]
    assert jobs
    for job in jobs:
        before, _, after = job.partition(install)[0].partition("uses: ./.github/actions/resolve-sdk-python")
        assert "chmod +x sdk/bin/*" in before
        assert "uses: ./.github/actions/prepare-sdk-package-python" in after
    assert "PYTHON_BIN: ${{ github.workspace }}/sdk/bin/termin_python" in workflow
    assert "build/Release/ctest-execution-manifest.json" in workflow


@pytest.mark.skipif(os.name == "nt", reason="Bash lint frontend")
def test_cpp_lint_selects_sdk_build_python_for_bindings(tmp_path: Path) -> None:
    script = REPO / "scripts/test/lint-cpp.sh"
    commands = tmp_path / "commands"
    commands.mkdir()
    build_env = tmp_path / "build environment"
    pinned = build_env / "bin/python"
    pinned.parent.mkdir(parents=True)
    host = commands / "python3"
    override = commands / "custom"
    for python in (pinned, host, override):
        python.write_text('#!/bin/sh\necho "doctor=$0"\n', encoding="utf-8")
        python.chmod(0o755)
    cmake = commands / "cmake"
    cmake.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n', encoding="utf-8")
    cmake.chmod(0o755)
    (tmp_path / "compile_commands.json").write_text("[]", encoding="utf-8")
    env = {
        "PATH": f"{commands}{os.pathsep}{os.environ['PATH']}",
        "BUILD_DIR": str(tmp_path),
        "TERMIN_PYTHON_BUILD_ENV": str(build_env),
    }
    for args, extra, expected in (
        ([], {}, host),
        (["--python-bindings"], {}, pinned),
        (["--python-bindings"], {"PYTHON_EXECUTABLE": str(override)}, override),
        (["--python-bindings"], {"PYTHON_BIN": str(override), "PYTHON_EXECUTABLE": str(host)}, override),
    ):
        output = subprocess.check_output(
            ["bash", str(script), "--configure-only", *args], env=env | extra, text=True,
        )
        assert f"doctor={expected}" in output
        assert f"-DPython_EXECUTABLE={expected}" in output


def test_native_aggregates_build_shader_compiler() -> None:
    root = (REPO / "CMakeLists.txt").read_text(encoding="utf-8")
    for aggregate in ("termin_native_tests", "termin_native_tests_with_window"):
        assert f"add_dependencies({aggregate} termin_shaderc)" in root


@pytest.mark.parametrize("suffix, target, runtime, temp, cache", [
    ("sh", '--target "$CTEST_BUILD_AGGREGATE"', 'CTEST_RUNTIME_ROOT="$BUILD_DIR/ctest-runtime"',
     'export TMPDIR="$CTEST_TEMP_ROOT"', 'export TERMIN_SDK_SHADER_CACHE_ROOT="$CTEST_SHADER_CACHE_ROOT"'),
    ("ps1", "-Target @($CtestBuildAggregate)", 'Join-Path $BuildDir "ctest-runtime"',
     "$env:TEMP = $CtestTempRoot", "$env:TERMIN_SDK_SHADER_CACHE_ROOT = $CtestShaderCacheRoot"),
], ids=["bash", "powershell"])
def test_cpp_runners_build_selected_aggregate_and_isolate_cache(suffix, target, runtime, temp, cache) -> None:
    runner = (REPO / f"scripts/test/cpp.{suffix}").read_text(encoding="utf-8")
    assert "--prepare-run" in runner
    assert target in runner
    assert runtime in runner
    assert temp in runner
    assert cache in runner


def test_release_ctest_targets_keep_c_and_cpp_assertions_active(tmp_path: Path) -> None:
    build = tmp_path / "build"
    for extension in ("c", "cpp"):
        (tmp_path / f"assertions.{extension}").write_text(
            """#include <assert.h>
int main(void) {
    int count = 0;
    assert(++count == 1);
    return count != 1;
}
""", encoding="utf-8",
        )
    (tmp_path / "production.cpp").write_text(
        """#ifndef NDEBUG
#error production target must retain Release NDEBUG semantics
#endif
int main() { return 0; }
""", encoding="utf-8",
    )
    (tmp_path / "CMakeLists.txt").write_text(
        """cmake_minimum_required(VERSION 3.19)
project(test_assertion_policy LANGUAGES C CXX)
enable_testing()
include("${TEST_METADATA}")

foreach(lang IN ITEMS c cpp)
    add_executable(${lang}_assertions assertions.${lang})
    add_test(NAME ${lang}_side_effect COMMAND ${lang}_assertions)
    termin_set_test_build_target(${lang}_side_effect ${lang}_assertions)
endforeach()
add_executable(production_tool production.cpp)
add_test(NAME production_tool_smoke COMMAND production_tool)
termin_set_test_build_target(production_tool_smoke production_tool PRESERVE_RELEASE_SEMANTICS)
termin_label_tests_in_directory(test-module)
""", encoding="utf-8",
    )
    subprocess.run([
        "cmake", "-S", str(tmp_path), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release",
        f"-DTEST_METADATA={(REPO / 'cmake/TerminTestMetadata.cmake').as_posix()}",
    ], check=True)
    subprocess.run(["cmake", "--build", str(build), "--config", "Release"], check=True)
    subprocess.run([
        "ctest", "--test-dir", str(build), "-C", "Release", "--output-on-failure", "--no-tests=error",
    ], check=True)


def test_windows_cmake_helper_builds_multiple_targets_as_one_solution_graph() -> None:
    helper = (REPO / "scripts/Invoke-CMakeBuild.ps1").read_text(encoding="utf-8")

    assert "$Target.Count -gt 1" in helper
    assert "\"/t:$($Target -join ';')\"" in helper
    assert "Get-TerminVisualStudioSolution" in helper
    assert "& $msbuildPath @msbuildArgs" in helper

import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path
from unittest.mock import Mock

import pytest

from termin_build import sdk
from termin_build.python_abi import PythonAbiIdentity
from termin_build.sdk_build_support import _build_environment_python, _sdk_build_environment_root
from termin_build.sdk_profiles import SDK_PROFILES_RELATIVE


REPO_ROOT = Path(__file__).resolve().parents[3]


@pytest.fixture(autouse=True)
def _isolate_sdk_build_environment(monkeypatch):
    """Keep mocked builds and their metadata inside each test's synthetic repo."""
    for variable in (
        "SDK_PREFIX", "BUILD_DIR", "WHEEL_DIR", "TERMIN_SDK_PROFILE",
        "TERMIN_SDK", "TERMIN_ARTIFACT_MANIFEST", "TERMIN_CORE_SDK",
        "TERMIN_CORE_BUILD_ID", "PYTHON_BIN", "PYTHON_EXECUTABLE",
    ):
        monkeypatch.delenv(variable, raising=False)


@pytest.fixture
def build_repo(tmp_path, monkeypatch):
    manifest = tmp_path / SDK_PROFILES_RELATIVE
    manifest.parent.mkdir()
    shutil.copyfile(REPO_ROOT / SDK_PROFILES_RELATIVE, manifest)
    monkeypatch.setattr(sdk, "prepare_pinned_python_build_environment", lambda root: root / "python")
    monkeypatch.setattr(sdk, "prepare_slang_toolchain", lambda root, python: root / "slangc")
    return tmp_path


@pytest.mark.parametrize(("profile", "prefix", "build_dir"), [
    ("full", "sdk", "Release"),
    ("core", "sdk-core", "Release-core"),
])
def test_sdk_passes_profile_paths_and_toolchain_to_child_stage(
    build_repo, monkeypatch, profile, prefix, build_dir,
):
    run = Mock(return_value=1)
    monkeypatch.setattr(sdk, "_run", run)

    result = sdk.run_sdk_build(
        build_repo, "Release", [], build_csharp=True, dry_run=False, profile_name=profile,
    )

    assert result == 1
    run.assert_called_once()
    assert f"--profile={profile}" in run.call_args.args[0]
    env = run.call_args.kwargs["env"]
    assert env["PYTHON_BIN"] == env["PYTHON_EXECUTABLE"] == str(build_repo / "python")
    assert env["TERMIN_SLANGC"] == str(build_repo / "slangc")
    assert env["SDK_PREFIX"] == str(build_repo / prefix)
    assert env["BUILD_DIR"] == str(build_repo / "build" / build_dir)


def test_sdk_build_checks_runtime_before_starting_any_stage(build_repo, monkeypatch, capsys):
    def report_lock(sdk_prefix):
        assert sdk_prefix == build_repo / "sdk"
        raise RuntimeError("SDK Python runtime file is in use")

    monkeypatch.setattr(sdk, "check_windows_python_runtime_writable", report_lock)
    monkeypatch.setattr(
        sdk, "prepare_pinned_python_build_environment",
        lambda _root: pytest.fail("a locked SDK must be detected before toolchain setup"),
    )

    result = sdk.run_sdk_build(build_repo, "Release", [], build_csharp=True, dry_run=False)
    assert result == 1
    assert "SDK Python runtime file is in use" in capsys.readouterr().err


@pytest.mark.parametrize(("platform", "options", "profile", "csharp_profile"), [
    ("linux", [], "full", None),
    ("linux", ["--csharp"], "full", "full"),
    ("win32", [], "full", "full"),
    ("win32", ["--profile=graphics"], "graphics", "plot-d3d11"),
])
def test_build_cli_selects_platform_stages_and_forwards_options(
    monkeypatch, capsys, platform, options, profile, csharp_profile,
):
    monkeypatch.setattr(sys, "platform", platform)
    if platform == "win32":
        monkeypatch.setattr(
            shutil, "which", lambda name: "C:/Program Files/PowerShell/7/pwsh.exe" if name == "pwsh" else None,
        )

    flags = ["--no-parallel", "--no-sdl", "--no-vulkan", "--no-opengl"]
    assert sdk.main(["build", "--dry-run", *options, *flags]) == 0
    output = capsys.readouterr().out.replace("\\", "/")
    if platform == "win32":
        assert "pwsh.exe -ExecutionPolicy Bypass -File" in output
        prefix = "sdk" if profile == "full" else "sdk-graphics"
        assert f"{prefix}/python/Lib/site-packages" in output

    suffix = "ps1" if platform == "win32" else "sh"
    forwarded = " ".join(flags)
    assert f"scripts/build/bindings.{suffix} --profile={profile} {forwarded}" in output
    if csharp_profile is None:
        assert "scripts/build/csharp." not in output
        assert "--csharp" in output
    else:
        assert f"scripts/build/csharp.{suffix} --profile={csharp_profile} {forwarded}" in output


@pytest.mark.skipif(sys.platform != "linux", reason="requires the Linux build scripts")
@pytest.mark.parametrize(("stage", "profile"), [
    ("csharp", "full"), ("csharp", "plot-d3d11"), ("bindings", "core"),
])
def test_linux_stage_forwards_profile_to_cmake(tmp_path, stage, profile):
    script = Path("scripts/build") / f"{stage}.sh"
    (tmp_path / script.parent).mkdir(parents=True)
    (tmp_path / "termin-csharp").mkdir()
    shutil.copyfile(REPO_ROOT / script, tmp_path / script)
    # Stub tool checks and stop at the first CMake invocation, before the build.
    command = r"""
        swig() { :; }
        dotnet() { :; }
        cmake() { printf '%s\n' "$@"; exit 0; }
        source "$@"
    """
    result = subprocess.run(
        ["bash", "-c", command, "--", str(script), f"--profile={profile}", "--no-vulkan", "--no-opengl"],
        cwd=tmp_path, capture_output=True, text=True,
        env={
            **os.environ,
            "PYTHON_BIN": "true",
            "TERMIN_USE_BUNDLED_SDL2": "ON",
            "TERMIN_ENABLE_SHADERC": "OFF",
            "SDK_PREFIX": str(tmp_path / "sdk"),
            "BUILD_DIR": str(tmp_path / "build"),
        },
    )
    assert result.returncode == 0, result.stdout + result.stderr
    options = result.stdout.splitlines()
    if stage == "bindings":
        assert {
            "-DTERMIN_SDK_PROFILE=core", "-DTERMIN_BUILD_BUILTIN_SHADER_ARTIFACTS=OFF",
            "-DTERMIN_USE_BUNDLED_SDL2=ON", "-DTGFX2_ENABLE_SHADERC=OFF", "-DCMAKE_INSTALL_LIBDIR=lib",
        } <= set(options)
    else:
        assert f"-DTERMIN_CSHARP_PROFILE={profile}" in options


def test_csharp_swig_and_resources_belong_to_the_configured_build_profile() -> None:
    cmake = (REPO_ROOT / "termin-csharp/CMakeLists.txt").read_text(encoding="utf-8")
    props = (REPO_ROOT / "termin-csharp/cmake/TerminCsharpGeneratedProfile.props.in").read_text(encoding="utf-8")
    project = (REPO_ROOT / "termin-csharp/Termin.Native/Termin.Native.csproj").read_text(encoding="utf-8")

    assert "set(UseSWIG_MODULE_VERSION 2)" in cmake
    assert '${CMAKE_CURRENT_BINARY_DIR}/swig/${TERMIN_CSHARP_PROFILE}/managed' in cmake
    assert "<TerminCsharpSwigSources>@CMAKE_SWIG_OUTDIR@</TerminCsharpSwigSources>" in props
    assert 'Include="$(TerminCsharpSwigSources)/*.cs"' in project
    assert "<TerminCsharpSdkShareDir>@TERMIN_CSHARP_SDK_SHARE_DIR@</TerminCsharpSdkShareDir>" in props
    assert 'Include="$(TerminCsharpSdkShareDir)/**/*"' in project
    assert r'Link="share\termin\%(RecursiveDir)%(Filename)%(Extension)"' in project
    assert "Termin.Native/share/termin" not in cmake


@pytest.mark.parametrize("stage", ["cpp", "bindings"])
def test_windows_native_graphs_always_build_d3d11_shader_artifacts(stage):
    windows_script = (REPO_ROOT / f"scripts/build/{stage}.ps1").read_text(encoding="utf-8")

    assert '$TerminBuildBuiltinShaderArtifacts = "ON"' in windows_script
    assert '$TerminBuiltinShaderArtifactTargets = if ($TerminEnableOpenGl -eq "ON") {' in windows_script
    assert '"d3d11;opengl330"' in windows_script
    assert re.search(r'}\s*else\s*{\s*"d3d11"\s*}', windows_script)


@pytest.mark.parametrize(("options", "targets"), [
    ("graphics --no-vulkan --no-opengl", "d3d11"),
    ("graphics --no-vulkan --opengl", "d3d11;opengl330"),
    ("graphics --vulkan --no-opengl", "d3d11;vulkan"),
    ("full --vulkan --opengl", "d3d11;vulkan;opengl330"),
    ("core --vulkan --opengl", ""),
])
def test_windows_cpp_tests_build_artifacts_for_each_enabled_backend(tmp_path, options, targets):
    powershell = shutil.which("pwsh") or shutil.which("powershell")
    if not powershell:
        pytest.skip("requires PowerShell")
    # Re-entering termin_python sets TERMIN_SDK to its own installation,
    # which conflicts with the empty SDK prefix for this configuration.
    tools_python = _build_environment_python(_sdk_build_environment_root(REPO_ROOT))
    if not tools_python.is_file():
        tools_python = Path(sys.executable)
    # Capture the actual CMake arguments before configuration or compilation.
    command = """
        function cmake {
            $args | Where-Object { $_ -like '-DTERMIN*SHADER_ARTIFACT*' }
            exit 0
        }
        & ./scripts/test/cpp.ps1 --no-python --profile """ + options
    result = subprocess.run(
        [powershell, "-NoProfile", "-NonInteractive", "-Command", command],
        cwd=REPO_ROOT, capture_output=True, text=True,
        env={
            **os.environ,
            "BUILD_DIR": str(tmp_path / "build"),
            "SDK_PREFIX": str(tmp_path / "sdk"),
            "TERMIN_TEST_TOOLS_PYTHON": str(tools_python),
            "TERMIN_SLANGC": str(tmp_path / "unused-slangc"),
        },
    )
    assert result.returncode == 0, result.stdout + result.stderr
    enabled = "ON" if targets else "OFF"
    assert f"-DTERMIN_BUILD_BUILTIN_SHADER_ARTIFACTS={enabled}" in result.stdout.splitlines()
    assert f"-DTERMIN_BUILTIN_SHADER_ARTIFACT_TARGETS={targets}" in result.stdout.splitlines()


def test_sdk_build_publishes_and_verifies_canonical_wheelhouse(build_repo, monkeypatch):
    monkeypatch.setattr(sdk, "_run", lambda *args, **kwargs: 0)
    monkeypatch.setattr(sdk, "_python_version_and_paths", lambda python: PythonAbiIdentity.current().to_dict())
    stages = [
        "install_python_packages",
        "write_artifacts",
        "_publish_runtime_wheelhouse",
        "_verify_library_wheel_subset_install",
        "verify_sdk",
    ]
    calls = []
    for stage in stages:
        monkeypatch.setattr(sdk, stage, lambda *args, stage=stage, **kwargs: calls.append(stage) or 0)

    assert sdk.run_sdk_build(build_repo, "Release", [], build_csharp=False, dry_run=False) == 0
    assert calls == stages


def test_wheelhouse_cli_passes_selected_destination_and_profile_paths(tmp_path, monkeypatch):
    collected = {}
    monkeypatch.setattr(sdk, "prepare_pinned_python_build_environment", lambda root: Path("python"))
    monkeypatch.setattr(sdk, "build_wheelhouse", lambda **kw: collected.update(kw) or 0)
    monkeypatch.setenv("TERMIN_SDK_PROFILE", "graphics")
    monkeypatch.setenv("WHEEL_DIR", str(tmp_path / "explicit default"))
    assert sdk.main(["wheels", "--debug"]) == 0
    assert collected["wheel_dir"] == tmp_path / "explicit default"
    assert collected["build_dir"].name == "Debug-graphics"
    assert sdk.main(["wheels", "--no-parallel", "--wheel-dir", str(tmp_path / "wheels"), "--force"]) == 0
    assert collected["wheel_dir"] == tmp_path / "wheels"
    assert collected["build_dir"].name == "Release-graphics"


@pytest.mark.parametrize("options", [
    pytest.param([], id="empty-env"),
    pytest.param(["--wheel-dir="], id="empty-option"),
    pytest.param(["--wheel-dir", "   "], id="whitespace"),
    pytest.param(["--wheel-dir", "--force"], id="missing-value"),
    pytest.param(["--dry-ru"], id="abbreviated-flag"),
    pytest.param(["--wheel-dir", "."], id="cwd"),
    pytest.param(["--wheel-dir", ".."], id="parent"),
    pytest.param(["--force", "--wheel-dir", "project"], id="unmanaged-directory"),
])
def test_wheelhouse_cli_rejects_invalid_options_before_build(tmp_path, monkeypatch, options):
    monkeypatch.chdir(tmp_path)
    root = tmp_path / "project"
    root.mkdir()
    marker = root / "notes"
    marker.write_text("keep")
    monkeypatch.setenv("WHEEL_DIR", str(tmp_path / "new") if options else "")
    monkeypatch.setattr(
        sdk, "prepare_pinned_python_build_environment",
        lambda root: pytest.fail("invalid output must not start a build"),
    )
    try:
        result = sdk.main(["--repo-root", str(REPO_ROOT), "wheels", *options])
    except SystemExit as error:
        result = error.code
    assert result == 2
    assert marker.read_text() == "keep"


def test_preview_wheels_does_not_create_outputs(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(
        sdk, "prepare_pinned_python_build_environment",
        lambda root: pytest.fail("a preview must not start a build"),
    )
    wheel_dir = tmp_path / "sdk wheels"
    assert sdk.main(["wheels", "--wheel-dir", str(wheel_dir), "--dry-run"]) == 0
    assert str(wheel_dir) in capsys.readouterr().out
    assert not wheel_dir.exists()


def test_write_android_capabilities_records_placeholder_and_full_abis(tmp_path):
    sdk_root = tmp_path / "sdk"
    android_sdk_root = sdk_root / "android"
    vulkan_library = tmp_path / "ndk/libvulkan.so"
    vulkan_library.parent.mkdir(parents=True)
    vulkan_library.write_bytes(b"vulkan")

    loader = android_sdk_root / "arm64-v8a/lib/libopenxr_loader.so"
    loader.parent.mkdir(parents=True)
    loader.write_bytes(b"openxr")

    for abi, headers in (("x86_64", "OFF"), ("arm64-v8a", "ON")):
        build_dir = tmp_path / abi
        build_dir.mkdir()
        (build_dir / "CMakeCache.txt").write_text(
            f"TERMIN_OPENXR_HAS_HEADERS:INTERNAL={headers}\n"
            "TERMIN_ENABLE_VULKAN:BOOL=ON\n"
            f"ANDROID_VULKAN_LIB:FILEPATH={vulkan_library}\n",
            encoding="utf-8",
        )
        assert sdk.write_android_capabilities(
            sdk_root=sdk_root, android_sdk_root=android_sdk_root, abi=abi, build_dir=build_dir,
        ) == 0

    placeholder = json.loads(
        (android_sdk_root / "x86_64/share/termin/android-capabilities.json").read_text(encoding="utf-8")
    )
    manifest = json.loads((sdk_root / "termin-sdk-capabilities.json").read_text(encoding="utf-8"))
    assert placeholder["openxr_headers"] is False
    assert placeholder["openxr_loader"] is False
    assert placeholder["vulkan"] is True
    assert manifest["platforms"]["android"] == {
        "abis": ["arm64-v8a", "x86_64"],
        "python_runtime": False,
        "vulkan": True,
    }
    assert manifest["platforms"]["quest_openxr"] == {
        "abis": ["arm64-v8a"],
        "openxr_headers": True,
        "openxr_loader": True,
        "vulkan": True,
    }


@pytest.mark.parametrize("obsolete_flag", ["--no-wheels", "--wheels"])
def test_sdk_build_rejects_removed_wheel_flags(obsolete_flag, capsys):
    result = sdk.main(["build", obsolete_flag, "--dry-run"])

    captured = capsys.readouterr()
    assert result == 2
    assert f"{obsolete_flag} was removed" in captured.err

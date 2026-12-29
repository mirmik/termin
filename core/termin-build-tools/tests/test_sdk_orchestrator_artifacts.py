import hashlib
import json
import struct
import sys
from pathlib import Path

import pytest

from termin_build import (
    artifact_manifest,
    sdk,
    sdk_artifact_publication,
    sdk_bundled_python,
    sdk_native_artifacts,
    sdk_verification,
)
from termin_build.package_manifest import NativeExtension, PackageEntry
from termin_build.python_abi import PythonAbiIdentity
from termin_build.sdk_doctor import load_doctor_profiles


REPO_ROOT = Path(__file__).resolve().parents[3]
DOCTOR_PROFILES = load_doctor_profiles(REPO_ROOT)


def _write(path: Path, payload: bytes = b"native") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(payload)
    return path


@pytest.mark.parametrize(
    "profile_name",
    [
        "sdk", "sdk-cpp", "sdk-bindings", "cpp-tests",
        "sdk-graphics", "sdk-cpp-graphics", "sdk-bindings-graphics",
    ],
)
def test_native_build_profiles_require_shader_compiler_submodules(profile_name):
    profile = DOCTOR_PROFILES.profile(profile_name)
    assert "termin-thirdparty/eigen" in profile.submodules
    assert "termin-thirdparty/spirv-cross" in profile.submodules


@pytest.mark.parametrize(
    "library, expected", [("libtermin_base.so", 0), ("libtermin_graphics.so", 1)]
)
def test_core_product_boundary(tmp_path, library, expected):
    _write(tmp_path / "lib" / library)
    assert sdk_verification.verify_forbidden_product_content(
        tmp_path, ("termin-graphics", "termin/assets", "termin/engine", "termin_graphics")
    ) == expected


@pytest.mark.parametrize(
    "windows, expected",
    [(False, "required copy backend not found in PATH: rsync"), (True, "pip is not available")],
)
def test_sdk_doctor_reports_missing_tools(tmp_path, monkeypatch, capsys, windows, expected):
    monkeypatch.setattr(sdk, "_is_windows", lambda: windows)
    monkeypatch.setattr(
        sdk.shutil, "which", lambda tool: None if tool == "rsync" else f"/usr/bin/{tool}"
    )
    monkeypatch.setattr(sdk, "_nanobind_error", lambda: None)
    monkeypatch.setattr(sdk, "_pip_error", lambda: "pip is not available" if windows else None)
    monkeypatch.setattr(sdk, "_pip_cache_warning", lambda: None)
    monkeypatch.setattr(sdk, "missing_submodules", lambda _root, _paths, **_kwargs: [])

    assert sdk.doctor(
        repo_root=REPO_ROOT,
        profile_name="sdk",
        vulkan="OFF",
        init_submodules=False,
        require_nanobind=False,
        sdk_prefix=tmp_path / "sdk",
    ) == 1
    assert expected in capsys.readouterr().err


def _declare_binding(monkeypatch, *, optional=False):
    binding = NativeExtension(
        extension="termin.sample._sample_native",
        target="_sample_native",
        optional=optional,
        features=("sdl",),
    )
    package = PackageEntry(
        path="termin-sample",
        distribution="termin-sample",
        features=(),
        native_extensions=(binding,),
    )
    monkeypatch.setattr(sdk_artifact_publication, "_sdk_packages", lambda _root: [package])
    monkeypatch.setattr(sdk_artifact_publication, "_sdk_application_payloads", lambda _root: [])


def test_write_artifacts_records_install_path_and_runtime_dependencies(tmp_path, monkeypatch):
    _declare_binding(monkeypatch)
    build_dir = tmp_path / "build"
    sdk_prefix = tmp_path / "sdk"
    name = f"_sample_native.{PythonAbiIdentity.current().soabi}.so"
    build_artifact = _write(build_dir / "bin" / name)
    install_artifact = _write(sdk_prefix / "lib/python/termin/sample" / name)
    _write(sdk_prefix / "lib/libtermin_sample.so", b"runtime")
    monkeypatch.setattr(
        sdk_artifact_publication,
        "_native_runtime_dependencies",
        lambda _binary: ["libtermin_sample.so"],
    )

    assert sdk_artifact_publication.write_artifacts(
        tmp_path, build_dir, sdk_prefix, install_dir=sdk_prefix
    ) == 0
    data = json.loads((sdk_prefix / "termin-artifacts.json").read_text())
    assert data["schema"] == artifact_manifest.SCHEMA_VERSION
    assert data["manifest_kind"] == "termin-sdk-artifacts"
    assert data["python_abi"] == PythonAbiIdentity.current().to_dict()
    [artifact] = data["artifacts"]
    assert artifact["path"] == install_artifact.relative_to(sdk_prefix).as_posix()
    assert artifact["sha256"] == hashlib.sha256(b"native").hexdigest()
    assert artifact["runtime_dependencies"] == [
        {
            "name": "libtermin_sample.so",
            "path": "lib/libtermin_sample.so",
            "sha256": hashlib.sha256(b"runtime").hexdigest(),
        }
    ]
    assert artifact["features"] == ["sdl"]
    capabilities = json.loads(
        (sdk_prefix / "termin-sdk-capabilities.json").read_text(encoding="utf-8")
    )
    assert capabilities["platforms"]["desktop"]["os"] == (
        "windows" if sys.platform == "win32" else "linux"
    )
    assert capabilities["platforms"]["desktop"]["arch"] == "x86_64"
    build_data = json.loads(
        (build_dir / "termin-build-artifacts.json").read_text()
    )
    assert build_data["manifest_kind"] == "termin-build-artifacts"
    assert build_data["artifacts"][0]["path"] == str(build_artifact.resolve())


def test_native_runtime_dependencies_are_locale_independent(monkeypatch):
    captured_env = {}

    def run(command, **kwargs):
        captured_env.update(kwargs["env"])
        return sdk.subprocess.CompletedProcess(
            command,
            0,
            stdout=(
                " 0x0000000000000001 (NEEDED)             "
                "Совм. исп. библиотека: [libnanobind-ft.so]\n"
                " 0x0000000000000001 (NEEDED)             "
                "Совм. исп. библиотека: [libc.so.6]\n"
            ),
            stderr="",
        )

    monkeypatch.setattr(sdk_artifact_publication, "_is_windows", lambda: False)
    monkeypatch.setattr(sdk.subprocess, "run", run)

    dependencies = sdk_artifact_publication._native_runtime_dependencies(Path("extension.so"))

    assert dependencies == ["libnanobind-ft.so", "libc.so.6"]
    assert captured_env["LC_ALL"] == "C"
    assert captured_env["LANGUAGE"] == "C"


def test_pe_import_dependencies_reads_windows_import_table(tmp_path):
    image = bytearray(0x400)
    image[:2] = b"MZ"
    struct.pack_into("<I", image, 0x3C, 0x80)
    image[0x80:0x84] = b"PE\0\0"
    file_header = 0x84
    struct.pack_into("<H", image, file_header + 2, 1)
    struct.pack_into("<H", image, file_header + 16, 240)
    optional = file_header + 20
    struct.pack_into("<H", image, optional, 0x20B)
    struct.pack_into("<II", image, optional + 112 + 8, 0x1000, 40)
    section = optional + 240
    struct.pack_into("<IIII", image, section + 8, 0x200, 0x1000, 0x200, 0x200)
    struct.pack_into("<IIIII", image, 0x200, 0, 0, 0, 0x1080, 0)
    image[0x280:0x290] = b"nanobind-ft.dll\0"
    binary = tmp_path / "extension.pyd"
    binary.write_bytes(image)

    assert sdk_native_artifacts.pe_import_dependencies(binary) == ["nanobind-ft.dll"]


def test_pe_import_dependencies_rejects_non_pe_file(tmp_path):
    binary = tmp_path / "extension.pyd"
    binary.write_bytes(b"not a PE image")

    with pytest.raises(RuntimeError, match="missing DOS header"):
        sdk_native_artifacts.pe_import_dependencies(binary)


def test_native_runtime_dependencies_reports_readelf_failure(monkeypatch):
    def run(command, **_kwargs):
        return sdk.subprocess.CompletedProcess(
            command,
            1,
            stdout="",
            stderr="readelf: Error: Not an ELF file",
        )

    monkeypatch.setattr(sdk_artifact_publication, "_is_windows", lambda: False)
    monkeypatch.setattr(sdk.subprocess, "run", run)

    with pytest.raises(RuntimeError, match="Not an ELF file"):
        sdk_artifact_publication._native_runtime_dependencies(Path("extension.so"))


def test_write_artifacts_reports_missing_required_binding(tmp_path, monkeypatch, capsys):
    _declare_binding(monkeypatch)
    assert sdk_artifact_publication.write_artifacts(
        tmp_path, tmp_path / "build", tmp_path / "sdk"
    ) == 1
    err = capsys.readouterr().err
    assert "required native artifacts are missing" in err
    assert "termin.sample._sample_native" in err


def test_write_artifacts_prefers_windows_config_pyd_over_stale_bin_copy(tmp_path, monkeypatch):
    _declare_binding(monkeypatch)
    build_dir = tmp_path / "build"
    sdk_prefix = tmp_path / "sdk"
    abi = PythonAbiIdentity("3.12", "cp312-win_amd64", free_threaded=False, py_gil_disabled=False)
    name = f"_sample_native.{abi.soabi}.pyd"
    _write(build_dir / "bin" / name, b"stale")
    build_artifact = _write(build_dir / "bin/Release" / name)
    installed = _write(sdk_prefix / "python/Lib/site-packages/termin/sample" / name)
    monkeypatch.setattr(sdk_artifact_publication, "_native_runtime_dependencies", lambda _path: [])

    assert sdk_artifact_publication.write_artifacts(
        tmp_path, build_dir, sdk_prefix, python_abi=abi
    ) == 0
    data = json.loads((sdk_prefix / "termin-artifacts.json").read_text())
    [artifact] = data["artifacts"]
    assert artifact["path"] == installed.relative_to(sdk_prefix).as_posix()
    assert artifact["runtime_dependencies"] == []
    build_data = json.loads((build_dir / "termin-build-artifacts.json").read_text())
    assert build_data["artifacts"][0]["path"] == str(build_artifact.resolve())


def test_write_artifacts_ignores_stale_disabled_feature_extension(tmp_path, monkeypatch):
    _declare_binding(monkeypatch, optional=True)
    build_dir = tmp_path / "build"
    sdk_prefix = tmp_path / "sdk"
    _write(build_dir / "CMakeCache.txt", b"TERMIN_ENABLE_SDL:BOOL=OFF\n")
    name = f"_sample_native.{PythonAbiIdentity.current().soabi}.so"
    _write(build_dir / "bin" / name, b"stale")
    _write(sdk_prefix / "lib/python/termin/sample" / name, b"stale")

    assert sdk_artifact_publication.write_artifacts(tmp_path, build_dir, sdk_prefix) == 0
    manifest = json.loads((sdk_prefix / "termin-artifacts.json").read_text())
    assert manifest["artifacts"] == []


def test_verify_duplicate_libraries_reports_windows_duplicates(tmp_path, monkeypatch, capsys):
    _write(tmp_path / "bin/termin_bootstrap.dll")
    _write(tmp_path / "python/Lib/site-packages/termin_bootstrap.dll")
    monkeypatch.setattr(sdk_verification, "_is_windows", lambda: True)

    assert sdk.verify_no_duplicate_libraries(tmp_path) == 1
    assert "DUPLICATE: termin_bootstrap.dll" in capsys.readouterr().out


@pytest.mark.parametrize(
    "library, directories",
    [
        ("termin_bootstrap.dll", ["bin", "android/arm64-v8a", "csharp/runtimes/win-x64/native"]),
        ("Termin.Native.dll", ["csharp/lib", "csharp/lib/netstandard2.1"]),
        ("Termin.Wpf.dll", ["csharp/lib", "csharp/lib/netcoreapp3.1", "csharp/lib/net8.0-windows"]),
        (
            "libglfw.so",
            ["lib/python3.10/site-packages/glfw/x11", "lib/python3.10/site-packages/glfw/wayland"],
        ),
    ],
    ids=["platforms", "managed", "wpf", "glfw-backends"],
)
def test_scoped_library_copies_are_allowed(tmp_path, monkeypatch, library, directories):
    for directory in directories:
        _write(tmp_path / directory / library, directory.encode())
    monkeypatch.setattr(sdk_verification, "_is_windows", lambda: library.endswith(".dll"))

    assert sdk.verify_no_duplicate_libraries(tmp_path) == 0


def test_windows_python_runtime_copies_cli_and_allows_python_home_dll(tmp_path, monkeypatch):
    sdk_prefix = tmp_path / "sdk"
    host_python = tmp_path / "host-python"
    for stale in ("bin/python312.dll", "python/python312.dll", "python/python3.12.exe"):
        _write(sdk_prefix / stale, b"stale")
    launchers = {"python.exe", "python3.14t.exe", "pythonw.exe", "pythonw3.14t.exe"}
    libraries = {"python314t.dll", "python3t.dll"}
    for name in launchers | libraries:
        _write(host_python / name, name.encode())

    monkeypatch.setattr(sdk_bundled_python, "_is_windows", lambda: True)
    monkeypatch.setattr(sdk_verification, "_is_windows", lambda: True)

    sdk_bundled_python._copy_windows_python_runtime_executables(
        sdk_prefix,
        {
            "base_prefix": str(host_python),
            "prefix": str(host_python),
            "base_executable": str(host_python / "python.exe"),
            "executable": str(host_python / "python.exe"),
        },
    )

    bin_files = (sdk_prefix / "bin").glob("python*.dll")
    python_files = (sdk_prefix / "python").glob("python*")
    assert {p.name for p in bin_files if p.is_file()} == libraries
    assert {p.name for p in python_files if p.is_file()} == launchers | libraries
    assert sdk.verify_no_duplicate_libraries(sdk_prefix) == 0

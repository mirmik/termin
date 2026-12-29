import json
import os
from pathlib import Path
from subprocess import CompletedProcess
from unittest.mock import Mock

import pytest

from termin_build import (
    sdk,
    sdk_bundled_python,
    sdk_native_artifacts,
    sdk_python_install,
    sdk_python_layout,
    sdk_verification,
)


def test_python_interpreter_rejects_conflicting_overrides(tmp_path, monkeypatch):
    first = tmp_path / "python-a"
    second = tmp_path / "python-b"
    first.write_text("", encoding="utf-8")
    second.write_text("", encoding="utf-8")
    monkeypatch.setenv("PYTHON_BIN", str(first))
    monkeypatch.setenv("PYTHON_EXECUTABLE", str(second))

    with pytest.raises(RuntimeError, match="different interpreters"):
        sdk_python_layout._python_executable()


def test_verify_sdk_python_launcher_rejects_missing_launcher(tmp_path, capsys):
    sdk_prefix = tmp_path / "sdk"

    assert sdk.verify_sdk_python_launcher(sdk_prefix, import_roots=("termin.base",)) == 1
    assert "SDK Python launcher is missing" in capsys.readouterr().err


@pytest.mark.parametrize(
    "is_windows, import_roots",
    [
        (False, ("termin.base", "termin.engine")),
        (True, ("termin.base", "termin.engine")),
        (False, ("termin.base", "termin.plot", "termin.visual_scene")),
    ],
    ids=["linux-engine", "windows-engine", "linux-graphics"],
)
def test_verify_sdk_python_launcher_checks_platform_layout_isolation_and_imports(
    tmp_path, monkeypatch, is_windows, import_roots,
):
    sdk_prefix = tmp_path / "sdk"
    python_home = sdk_prefix / "python" if is_windows else sdk_prefix
    launcher = sdk_prefix / "bin" / ("termin_python.exe" if is_windows else "termin_python")
    launcher.parent.mkdir(parents=True)
    launcher.touch()
    info = {
        "sdk_root": str(sdk_prefix),
        "python_home": str(python_home),
        "isolated": True,
        "use_environment": False,
        "user_site": False,
    }
    run = Mock(side_effect=[CompletedProcess([], 0, stdout=json.dumps(info)), CompletedProcess([], 0)])
    monkeypatch.setattr(sdk_verification, "_is_windows", lambda: is_windows)
    monkeypatch.setattr(sdk_verification.subprocess, "run", run)

    assert sdk.verify_sdk_python_launcher(sdk_prefix, import_roots=import_roots) == 0
    diagnostics, smoke = run.call_args_list
    assert diagnostics.args[0] == [str(launcher), "--termin-info"]
    assert smoke.args[0][:2] == [str(launcher), "-c"]
    script = smoke.args[0][-1]
    for name in import_roots:
        assert name in script
    if "termin.engine" not in import_roots:
        assert "termin.engine" not in script
    for call in run.call_args_list:
        assert call.kwargs["env"]["PYTHONHOME"].endswith("__invalid_python_home__")
        assert call.kwargs["env"]["PYTHONPATH"].endswith("__invalid_python_path__")


def test_installed_artifact_selection_rejects_stale_python_abi(tmp_path):
    package_dir = tmp_path / "python" / "Lib" / "site-packages" / "termin" / "sample"
    package_dir.mkdir(parents=True)
    stale = package_dir / "_sample_native.cp312-win_amd64.pyd"
    expected = package_dir / "_sample_native.cp314t-win_amd64.pyd"
    stale.touch()
    expected.touch()
    python_abi = sdk.PythonAbiIdentity(
        version="3.14",
        soabi="cp314t-win_amd64",
        free_threaded=True,
        py_gil_disabled=True,
    )

    result = sdk_native_artifacts.find_installed_artifact(
        tmp_path,
        "termin.sample._sample_native",
        "_sample_native",
        python_abi=python_abi,
    )

    assert result == expected


def _linux_runtime(tmp_path, version="3.14", *, free_threaded=False):
    suffix = "t" if free_threaded else ""
    libdir = tmp_path / "host/lib"
    stdlib = libdir / f"python{version}{suffix}"
    include = tmp_path / "host/include" / stdlib.name
    (stdlib / "ensurepip").mkdir(parents=True)
    (stdlib / "os.py").touch()
    include.mkdir(parents=True)
    (include / "Python.h").write_bytes(b"header")
    (libdir / f"libpython{version}{suffix}.so").write_bytes(b"shared")
    return {
        "version": version,
        "soabi": f"cpython-{version.replace('.', '')}{suffix}-x86_64-linux-gnu",
        "free_threaded": free_threaded,
        "py_gil_disabled": free_threaded,
        "stdlib": str(stdlib),
        "include": str(include),
        "libdir": str(libdir),
    }


def _select_build_python(monkeypatch, info, *, windows=False):
    for module in (sdk_python_install, sdk_bundled_python, sdk_python_layout):
        monkeypatch.setattr(module, "_is_windows", lambda: windows)
    monkeypatch.setattr(sdk_python_install, "_python_executable", lambda: "python")
    monkeypatch.setattr(sdk_python_install, "_python_version_and_paths", lambda _python: info)


def test_bundled_python_runtime_replaces_stdlib_but_preserves_packages(tmp_path, monkeypatch):
    sdk_prefix = tmp_path / "sdk"
    bundled = sdk_prefix / "lib/python3.14"
    preserved = bundled / "site-packages/preserved.py"
    preserved.parent.mkdir(parents=True)
    preserved.write_bytes(b"installed")
    stale = bundled / "removed_in_new_runtime.py"
    stale.touch()
    info = _linux_runtime(tmp_path)
    stdlib = Path(info["stdlib"])
    (stdlib / "ctypes").mkdir()
    (stdlib / "ctypes/__init__.py").touch()
    config = stdlib / "config-3.14-x86_64-linux-gnu"
    config.mkdir()
    (config / "libpython3.14.a").write_bytes(b"static")
    monkeypatch.setattr(sdk_bundled_python, "_is_windows", lambda: False)

    result = sdk_bundled_python.ensure_bundled_python_runtime(
        sdk_prefix, python_executable=Path("python"), runtime_info=info,
    )

    assert result == bundled
    assert (sdk_prefix / "lib/libpython3.14.so").read_bytes() == b"shared"
    assert (sdk_prefix / "include/python3.14/Python.h").read_bytes() == b"header"
    assert not (bundled / config.name).exists()
    assert (bundled / "ctypes/__init__.py").is_file()
    assert not stale.exists()
    assert preserved.read_bytes() == b"installed"


def test_prepare_windows_runtime_copies_exact_development_import_library(tmp_path, monkeypatch):
    sdk_prefix = tmp_path / "sdk"
    (sdk_prefix / "lib").mkdir(parents=True)
    (sdk_prefix / "lib/python312.lib").write_bytes(b"stale")
    runtime = tmp_path / "runtime"
    (runtime / "Lib").mkdir(parents=True)
    (runtime / "Lib/os.py").touch()
    (runtime / "libs").mkdir()
    (runtime / "libs/python314t.lib").write_bytes(b"canonical")
    (runtime / "libs/python3t.lib").write_bytes(b"stable-abi")
    info = {
        "version": "3.14",
        "soabi": "cp314t-win_amd64",
        "free_threaded": True,
        "py_gil_disabled": True,
        "stdlib": str(runtime / "Lib"),
        "base_prefix": str(runtime),
        "ldlibrary": "python314t.dll",
    }
    _select_build_python(monkeypatch, info, windows=True)

    assert sdk_python_install.prepare_build_python_runtime(sdk_prefix) == 0
    assert (sdk_prefix / "python/Lib/os.py").is_file()
    assert (sdk_prefix / "lib/python314t.lib").read_bytes() == b"canonical"
    assert not (sdk_prefix / "lib/python312.lib").exists()
    assert not (sdk_prefix / "lib/python3t.lib").exists()


def test_windows_runtime_lock_preserves_existing_stdlib(tmp_path, monkeypatch):
    sdk_prefix = tmp_path / "sdk"
    locked_dll = sdk_prefix / "bin" / "python314t.dll"
    locked_dll.parent.mkdir(parents=True)
    locked_dll.write_bytes(b"old runtime")
    old_stdlib = sdk_prefix / "python" / "Lib" / "encodings" / "__init__.py"
    old_stdlib.parent.mkdir(parents=True)
    old_stdlib.write_bytes(b"old stdlib")
    source_stdlib = tmp_path / "stdlib"
    source_stdlib.mkdir()
    open_path = Path.open

    def open_file(path, mode="r", *args, **kwargs):
        if path == locked_dll and mode == "r+b":
            raise PermissionError("DLL is in use")
        return open_path(path, mode, *args, **kwargs)

    monkeypatch.setattr(sdk_bundled_python, "_is_windows", lambda: True)
    monkeypatch.setattr(Path, "open", open_file)

    with pytest.raises(RuntimeError, match=r"python314t\.dll.*Close applications"):
        sdk_bundled_python.ensure_bundled_python_runtime(
            sdk_prefix,
            python_executable=Path("python"),
            runtime_info={"version": "3.14", "stdlib": str(source_stdlib)},
        )

    assert old_stdlib.read_bytes() == b"old stdlib"
    assert locked_dll.read_bytes() == b"old runtime"


def test_prepare_build_python_runtime_sanitizes_sdk_before_cmake(tmp_path, monkeypatch):
    sdk_prefix = tmp_path / "sdk"
    bundled = sdk_prefix / "lib/python3.14"
    config = bundled / "config-3.14-x86_64-linux-gnu"
    config.mkdir(parents=True)
    (config / "libpython3.14.a").write_bytes(b"static")
    (bundled / "ensurepip").mkdir()
    (bundled / "os.py").touch()
    info = _linux_runtime(tmp_path)
    info["stdlib"] = str(tmp_path / "unused")  # Reuse the complete bundled stdlib.
    _select_build_python(monkeypatch, info)

    assert sdk_python_install.prepare_build_python_runtime(sdk_prefix) == 0
    assert not config.exists()
    assert (sdk_prefix / "lib/libpython3.14.so").read_bytes() == b"shared"


def test_prepare_build_python_runtime_rejects_unsupported_python_without_mutation(
    tmp_path,
    monkeypatch,
    capsys,
):
    sdk_prefix = tmp_path / "sdk"
    bundled_py_dir = sdk_prefix / "lib" / "python3.14t"
    (bundled_py_dir / "site-packages").mkdir(parents=True)
    (bundled_py_dir / "os.py").write_bytes(b"existing stdlib\n")
    (bundled_py_dir / "site-packages" / "installed.py").write_bytes(b"existing package\n")
    (sdk_prefix / "lib" / "libpython3.14t.so.1.0").write_bytes(b"existing shared library")
    header = sdk_prefix / "include" / "python3.14t" / "Python.h"
    header.parent.mkdir(parents=True)
    header.write_bytes(b"existing header\n")

    _select_build_python(monkeypatch, _linux_runtime(tmp_path, "3.10"))

    def snapshot() -> dict[str, bytes | None]:
        return {
            path.relative_to(sdk_prefix).as_posix(): (None if path.is_dir() else path.read_bytes())
            for path in sorted(sdk_prefix.rglob("*"))
        }

    before = snapshot()
    result = sdk_python_install.prepare_build_python_runtime(sdk_prefix)

    assert result == 1
    assert snapshot() == before
    error = capsys.readouterr().err
    assert "failed to validate SDK build Python" in error
    assert "got Python 3.10 with ABI cp310" in error


@pytest.mark.parametrize(
    "free_threaded, previous_runtime, expected",
    [(False, None, "python3.14"), (True, "python3.10", "python3.14t")],
    ids=["clean", "migrate-to-free-threaded"],
)
def test_prepare_build_python_runtime_installs_selected_abi(
    tmp_path, monkeypatch, free_threaded, previous_runtime, expected,
):
    sdk_prefix = tmp_path / "sdk"
    lib = sdk_prefix / "lib"
    if previous_runtime:
        (lib / previous_runtime).mkdir(parents=True)
    _select_build_python(monkeypatch, _linux_runtime(tmp_path, free_threaded=free_threaded))

    assert sdk_python_install.prepare_build_python_runtime(sdk_prefix) == 0
    assert list(lib.glob("python3.*")) == [lib / expected]
    assert (lib / expected / "os.py").is_file()
    assert (lib / expected / "site-packages").is_dir()
    assert (lib / f"lib{expected}.so").read_bytes() == b"shared"


@pytest.fixture
def linux_sdk(tmp_path, monkeypatch):
    monkeypatch.setattr(sdk_python_layout, "_is_windows", lambda: False)
    monkeypatch.setattr(sdk_python_layout, "_python_executable", lambda: "python")
    monkeypatch.setattr(
        sdk_python_layout, "_python_version_and_paths",
        lambda _python: {"version": "3.14", "free_threaded": True},
    )
    return tmp_path / "sdk"


@pytest.mark.parametrize(
    "runtimes, reason",
    [
        (("python3.14", "python3.14t"), "multiple bundled Python runtimes"),
        (("python3.14",), "SDK Python ABI mismatch"),
    ],
    ids=["multiple", "wrong-abi"],
)
def test_sdk_python_layout_rejects_incompatible_runtimes(linux_sdk, runtimes, reason):
    for name in runtimes:
        (linux_sdk / "lib" / name / "site-packages").mkdir(parents=True)
    with pytest.raises(RuntimeError, match=reason):
        sdk.resolve_sdk_python_layout(linux_sdk)


def test_sdk_python_layout_can_require_native_bindings(linux_sdk):
    site_packages = linux_sdk / "lib/python3.14t/site-packages"
    base = site_packages / "termin/base"
    base.mkdir(parents=True)
    assert sdk.resolve_sdk_python_layout(linux_sdk) == site_packages
    with pytest.raises(RuntimeError, match="native bindings were not found"):
        sdk.resolve_sdk_python_layout(linux_sdk, require_native_bindings=True)

    (base / "_base_native.cpython-314t-x86_64-linux-gnu.so").touch()
    assert sdk.resolve_sdk_python_layout(linux_sdk, require_native_bindings=True) == site_packages


def test_publish_cmake_python_install_normalizes_staged_bindings(tmp_path, linux_sdk):
    install_dir = tmp_path / "install"
    site_packages = linux_sdk / "lib/python3.14t/site-packages"
    legacy_termin_base = install_dir / "lib" / "python" / "termin" / "base"
    staged_package = install_dir / "lib/python3.14/site-packages/termin/editor"
    site_packages.mkdir(parents=True)
    legacy_termin_base.mkdir(parents=True)
    staged_package.mkdir(parents=True)
    native_name = "_base_native.cpython-314t-x86_64-linux-gnu.so"
    (legacy_termin_base / native_name).write_bytes(b"native")
    (legacy_termin_base / "__init__.py").write_text("", encoding="utf-8")
    cache_dir = legacy_termin_base / "__pycache__"
    cache_dir.mkdir()
    (cache_dir / "__init__.cpython-314.pyc").write_bytes(b"bytecode")
    (staged_package / "runtime.py").write_text("VALUE = 1\n", encoding="utf-8")

    assert sdk.publish_cmake_python_install(install_dir, linux_sdk) == site_packages
    assert (site_packages / "termin/base" / native_name).read_bytes() == b"native"
    assert (site_packages / "termin/editor/runtime.py").read_text() == "VALUE = 1\n"
    assert not (linux_sdk / "lib/python").exists()
    assert not list(site_packages.rglob("__pycache__"))
    assert not list(site_packages.rglob("*.pyc"))


@pytest.fixture
def linux_publication(tmp_path, linux_sdk):
    site_packages = linux_sdk / "lib/python3.14t/site-packages"
    base = site_packages / "termin/base"
    base.mkdir(parents=True)
    (base / "_base_native.so").write_bytes(b"base")
    return tmp_path / "install", linux_sdk, site_packages


@pytest.mark.skipif(os.name == "nt", reason="POSIX replacement of open files")
@pytest.mark.parametrize(
    "root, module",
    [
        ("lib/python", "_sample.so"),
        ("lib/python3.14/site-packages", "termin/engine/_engine_native.cpython-314t.so"),
    ],
)
def test_publish_preserves_open_extension(linux_publication, root, module):
    install_dir, sdk_prefix, site_packages = linux_publication
    source = install_dir / root / module
    target = site_packages / module
    source.parent.mkdir(parents=True)
    target.parent.mkdir(parents=True, exist_ok=True)
    source.write_bytes(b"new extension")
    source.chmod(0o755)
    target.write_bytes(b"old")
    before = set(site_packages.rglob("*"))

    for previous in (b"old", b"new extension"):
        with target.open("rb") as loaded:
            sdk.publish_cmake_python_install(install_dir, sdk_prefix)
            assert loaded.read() == previous
            assert not os.path.samestat(os.fstat(loaded.fileno()), target.stat())
        assert target.read_bytes() == b"new extension"
        assert target.stat().st_mode == source.stat().st_mode
    assert set(site_packages.rglob("*")) == before


@pytest.mark.parametrize("failure", ["copy", "replace"])
def test_publish_discards_failed_extension(linux_publication, monkeypatch, failure):
    install_dir, sdk_prefix, site_packages = linux_publication
    source = install_dir / "lib/python/termin/base/_base_native.so"
    source.parent.mkdir(parents=True)
    source.write_bytes(b"replacement")
    target = site_packages / "termin/base" / source.name
    previous = target.stat()

    def fail_copy(src, dst):
        assert Path(dst).parent == target.parent
        Path(dst).write_bytes(b"partial")
        raise OSError("extension copy failed")

    def fail_replace(src, dst):
        assert Path(src).read_bytes() == source.read_bytes()
        assert Path(dst) == target
        raise OSError("extension replace failed")

    if failure == "copy":
        monkeypatch.setattr(sdk_python_layout.shutil, "copy2", fail_copy)
    else:
        monkeypatch.setattr(os, "replace", fail_replace)
    with pytest.raises(OSError, match=f"extension {failure} failed"):
        sdk.publish_cmake_python_install(install_dir, sdk_prefix)
    assert target.read_bytes() == b"base"
    assert os.path.samestat(previous, target.stat())
    assert list(target.parent.iterdir()) == [target]


def test_publish_cmake_python_modules_only_needs_no_bundled_runtime(tmp_path, linux_sdk):
    install_dir = tmp_path / "install"
    base = install_dir / "lib/python/termin/base"
    base.mkdir(parents=True)
    native_name = "_base_native.cpython-314t-x86_64-linux-gnu.so"
    (base / native_name).write_bytes(b"native")

    result = sdk.publish_cmake_python_install(install_dir, linux_sdk, modules_only=True)

    assert result == linux_sdk / "lib/python3.14t/site-packages"
    assert (result / "termin/base" / native_name).read_bytes() == b"native"


def test_publish_cmake_python_install_removes_windows_legacy_tree(
    tmp_path,
    monkeypatch,
):
    sdk_prefix = tmp_path / "sdk"
    site_packages = sdk_prefix / "python" / "Lib" / "site-packages"
    termin_base_dir = site_packages / "termin" / "base"
    legacy_package = sdk_prefix / "lib" / "python" / "termin" / "sample"
    termin_base_dir.mkdir(parents=True)
    legacy_package.mkdir(parents=True)
    (termin_base_dir / "_base_native.cp310-win_amd64.pyd").write_bytes(b"native")
    (legacy_package / "_sample_native.cp310-win_amd64.pyd").write_bytes(b"sample")

    monkeypatch.setattr(sdk_python_layout, "_is_windows", lambda: True)
    monkeypatch.setattr(sdk_python_layout, "_python_executable", lambda: "python.exe")
    monkeypatch.setattr(
        sdk_python_layout,
        "_python_version_and_paths",
        lambda _py_exec: {"version": "3.10"},
    )

    result = sdk.publish_cmake_python_install(sdk_prefix, sdk_prefix)

    assert result == site_packages
    assert (site_packages / "termin" / "sample" / "_sample_native.cp310-win_amd64.pyd").read_bytes() == b"sample"
    assert not (sdk_prefix / "lib" / "python").exists()

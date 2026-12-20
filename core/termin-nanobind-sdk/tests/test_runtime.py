from __future__ import annotations

import importlib.util
import json
import os
from pathlib import Path
import runpy
import types

import pytest

from termin_nanobind import runtime


class _DllDirectoryHandle:
    def __init__(self, path: str) -> None:
        self.path = path
        self.closed = False

    def close(self) -> None:
        self.closed = True


def _preload_from(path: Path, module: str | None = None) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(
        'from termin_nanobind.runtime import preload_sdk_libs\n'
        'preload_sdk_libs("termin_base")\n',
        encoding="utf-8",
    )
    if module is None:
        runpy.run_path(str(path))
        return
    spec = importlib.util.spec_from_file_location(module, path)
    assert spec is not None and spec.loader is not None
    spec.loader.exec_module(importlib.util.module_from_spec(spec))


def _library_pair(directory: Path, nanobind: str) -> list[Path]:
    directory.mkdir(parents=True)
    paths = [directory / f"lib{nanobind}.so", directory / "libtermin_base.so"]
    for path in paths:
        path.touch()
    return paths


@pytest.fixture
def preload_calls(tmp_path, monkeypatch) -> list[Path]:
    calls = []
    monkeypatch.setenv("TERMIN_SDK", str(tmp_path / "sdk"))
    monkeypatch.setattr(runtime, "_sdk_root", None)
    monkeypatch.setattr(runtime, "_preloaded", set())
    monkeypatch.setattr(runtime.sys, "platform", "linux")
    monkeypatch.setattr(runtime.ctypes, "CDLL", lambda path, mode: calls.append(Path(path)))
    monkeypatch.setattr(runtime, "_installed_product_lib_dirs", lambda: [])
    return calls


@pytest.mark.parametrize(
    ("root", "relative", "module"),
    [
        ("own/application/notes", "read.py", None),
        ("own/application/notes", "read.py", "read"),
        ("site-packages", "notes/__init__.py", "notes"),
        ("dist-packages", "notes/helper.py", "notes.helper"),
        ("checkout/python", "termin/base/__init__.py", "termin.base"),
        ("checkout/python", "base/__init__.py", "termin.base"),
    ],
)
def test_sdk_preload_ignores_libraries_outside_callers_package(
    tmp_path, preload_calls, root, relative, module
) -> None:
    nanobind = runtime._abi_runtime_library_name("nanobind")
    sdk = _library_pair(tmp_path / "sdk" / "lib", nanobind)
    _library_pair(tmp_path / "lib", nanobind)
    _library_pair(tmp_path / root / "lib", nanobind)

    _preload_from(tmp_path / root / relative, module)

    assert preload_calls == sdk


def test_overlay_preload_uses_nearest_bundled_libraries_inside_package(
    tmp_path, preload_calls
) -> None:
    nanobind = runtime._abi_runtime_library_name("nanobind")
    _library_pair(tmp_path / "sdk" / "lib", nanobind)
    source = tmp_path / "checkout" / "python" / "widgets"
    parent = _library_pair(source / "lib", nanobind)
    local = _library_pair(source / "draw" / "lib", nanobind)
    local[0].unlink()

    _preload_from(source / "draw" / "module.py", "widgets.draw.module")

    assert preload_calls == [parent[0], local[1]]


@pytest.mark.parametrize("free_threaded", [False, True])
def test_graphics_product_precedes_package_and_sdk(
    tmp_path, preload_calls, monkeypatch, free_threaded
) -> None:
    nanobind = "nanobind-ft" if free_threaded else "nanobind"
    monkeypatch.setattr(runtime.sysconfig, "get_config_var", lambda name: free_threaded)
    _library_pair(tmp_path / "sdk" / "lib", nanobind)
    package = tmp_path / "site-packages" / "termin" / "base"
    _library_pair(package / "lib", nanobind)
    profile = tmp_path / "site-packages" / "termin_graphics_profile"
    files = _library_pair(profile / "lib", nanobind)
    (profile / "native-libraries.json").write_text(
        json.dumps([path.name for path in files]), encoding="utf-8"
    )
    monkeypatch.setattr(runtime, "_installed_product_lib_dirs", lambda: [profile / "lib"])

    _preload_from(package / "__init__.py", "termin.base")

    assert preload_calls == files + files  # Manifest, then the two logical names.


def test_logical_nanobind_name_selects_interpreter_abi_runtime(monkeypatch) -> None:
    monkeypatch.setattr(
        runtime.sysconfig,
        "get_config_var",
        lambda name: 1 if name == "Py_GIL_DISABLED" else None,
    )
    assert runtime._abi_runtime_library_name("nanobind") == "nanobind-ft"
    assert runtime._abi_runtime_library_name("termin_base") == "termin_base"

    monkeypatch.setattr(runtime.sysconfig, "get_config_var", lambda _name: 0)
    assert runtime._abi_runtime_library_name("nanobind") == "nanobind"


def test_find_library_prefers_elf_soname_over_flattened_linker_name(tmp_path) -> None:
    linker_name = tmp_path / "libtermin_graphics2.so"
    soname = tmp_path / "libtermin_graphics2.so.0"
    linker_name.write_bytes(b"independent artifact copy")
    soname.write_bytes(b"runtime SONAME copy")

    assert runtime._find_library("termin_graphics2", [tmp_path]) == soname


def test_find_library_falls_back_to_unversioned_shared_library(tmp_path) -> None:
    library = tmp_path / "libnanobind-ft.so"
    library.write_bytes(b"unversioned runtime")

    assert runtime._find_library("nanobind-ft", [tmp_path]) == library


def test_installed_graphics_product_exposes_one_shared_library_root(
    tmp_path: Path, monkeypatch
) -> None:
    package_root = tmp_path / "termin_graphics_profile"
    lib_dir = package_root / "lib"
    lib_dir.mkdir(parents=True)
    spec = types.SimpleNamespace(submodule_search_locations=[str(package_root)])
    monkeypatch.setattr(runtime.importlib.util, "find_spec", lambda name: spec)

    assert runtime._installed_product_lib_dirs() == [lib_dir]


def test_installed_graphics_product_declares_exact_runtime_paths(
    tmp_path: Path, monkeypatch
) -> None:
    package_root = tmp_path / "termin_graphics_profile"
    library = package_root / "lib" / "libtermin_graphics2.so.0"
    library.parent.mkdir(parents=True)
    library.write_bytes(b"runtime")
    (package_root / "native-libraries.json").write_text(
        '["libtermin_graphics2.so.0"]', encoding="utf-8"
    )
    spec = types.SimpleNamespace(submodule_search_locations=[str(package_root)])
    monkeypatch.setattr(runtime.importlib.util, "find_spec", lambda name: spec)

    assert runtime._installed_product_library_paths() == [library]


def test_windows_dll_directory_handles_are_retained_idempotently_and_can_close(tmp_path, monkeypatch) -> None:
    local_dir = tmp_path / "package" / "lib"
    unrelated = tmp_path / "lib"
    profile = tmp_path / "termin_graphics_profile" / "lib"
    sdk_bin = tmp_path / "sdk" / "bin"
    sdk_lib = tmp_path / "sdk" / "lib"
    for directory in (local_dir, unrelated, profile, sdk_bin, sdk_lib):
        directory.mkdir(parents=True)

    calls: list[str] = []
    handles: list[_DllDirectoryHandle] = []

    def add_dll_directory(path: str) -> _DllDirectoryHandle:
        calls.append(path)
        handle = _DllDirectoryHandle(path)
        handles.append(handle)
        return handle

    monkeypatch.setattr(runtime.sys, "platform", "win32")
    monkeypatch.setattr(runtime, "_installed_product_lib_dirs", lambda: [profile])
    monkeypatch.setattr(runtime, "find_sdk", lambda: tmp_path / "sdk")
    monkeypatch.setattr(runtime.os, "add_dll_directory", add_dll_directory, raising=False)
    monkeypatch.setattr(runtime, "_windows_dll_directory_handles", {})

    _preload_from(local_dir.parent / "__init__.py", "package")
    _preload_from(tmp_path / "script.py")

    expected = [
        os.path.normcase(os.path.normpath(os.path.abspath(directory)))
        for directory in (profile, local_dir, sdk_bin, sdk_lib)
    ]
    assert calls == expected
    assert set(runtime._windows_dll_directory_handles) == set(expected)
    assert all(not handle.closed for handle in handles)

    runtime.close_windows_dll_directories()

    assert runtime._windows_dll_directory_handles == {}
    assert all(handle.closed for handle in handles)

"""Real native/Python cascade reload, including retained stale Python references."""
from __future__ import annotations

import ctypes
import json
import os
import shutil
import subprocess
import sys
import sysconfig
import time
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path
from unittest.mock import patch

import pytest

from termin.project_modules import runtime as runtime_module
from termin_modules import CppModuleBackend, ModuleEnvironment, ModuleRuntime, ModuleState, NativeModuleSymbols
from termin_nanobind.runtime import find_sdk


_PROBE = {"win32": "probe.dll", "darwin": "probe.dylib"}.get(sys.platform, "probe.so")


def _probe_source(version):
    return (
        '#include <termin_modules/native_module_abi.h>\n'
        'static int32_t init(const termin_native_module_host_v1*, termin_native_module_error*) { return 0; }\n'
        'TERMIN_NATIVE_MODULE_DESCRIPTOR_V1("probe", "1", "test", 0, init, init);\n'
        f'extern "C" TERMIN_NATIVE_MODULE_EXPORT int probe_value() {{ return {version}; }}\n'
    )


@pytest.fixture(scope="module")
def probe_binaries(tmp_path_factory):
    # Compile once. Only immutable bytes are shared, never project files or OS handles.
    sdk = find_sdk()
    assert sdk is not None
    source = tmp_path_factory.mktemp("probe")
    build = source / "build"
    cmake = [
        "cmake_minimum_required(VERSION 3.16)",
        "project(probe LANGUAGES CXX)",
        f'include_directories("{sdk.as_posix()}/include")',
    ]
    versions = (11, 22, 33)
    for version in versions:
        # Keep the library name identical across generations, including its SONAME.
        folder = source / str(version)
        folder.mkdir()
        (folder / "probe.cpp").write_text(_probe_source(version))
        (folder / "CMakeLists.txt").write_text(
            f"add_library(probe{version} SHARED probe.cpp)\n"
            f'set_target_properties(probe{version} PROPERTIES PREFIX "" OUTPUT_NAME probe)\n'
        )
        cmake.append(f"add_subdirectory({version})")
    (source / "CMakeLists.txt").write_text("\n".join(cmake) + "\n")
    subprocess.run(["cmake", "-S", source, "-B", build], check=True)
    subprocess.run(["cmake", "--build", build, "--config", "Release"], check=True)
    return {v: next((build / str(v)).rglob(_PROBE)).read_bytes() for v in versions}


@dataclass
class _NativeProject:
    runtime: runtime_module.ProjectModulesRuntime
    artifact: Path
    source: Path
    build_marker: Path
    binaries: dict[int, bytes]

    def publish(self, version):
        self.source.write_text(_probe_source(version))
        self.artifact.write_bytes(self.binaries[version])
        # File creation can use a coarser clock than the input watcher.
        now = time.time_ns()
        os.utime(self.artifact, ns=(now, now))


@pytest.fixture
def native_project(tmp_path: Path, monkeypatch, probe_binaries):
    (tmp_path / "Game.terminproj").write_text("{}", encoding="utf-8")
    source = tmp_path / "native"
    source.mkdir()
    artifact = tmp_path / _PROBE
    build_marker = tmp_path / "runtime-build.marker"
    (tmp_path / "runtime-build.cmake").write_text(
        'file(APPEND "runtime-build.marker" "built\\n")\n'
        f'file(TOUCH "{artifact.name}")\n'
    )
    (tmp_path / "probe.module").write_text(json.dumps({
        "name": "probe", "build": {
            "output": artifact.name, "command": "cmake -P runtime-build.cmake",
        }
    }))

    # No Python module should directly open artifact or retain its OS handle.
    package = tmp_path / "scripts" / "native_client"
    package.mkdir(parents=True)
    (package / "__init__.py").write_text(
        'from termin.project_modules.runtime import get_project_modules_runtime\n'
        'api = get_project_modules_runtime().bind_native_library("probe")\n'
        'call = api.probe_value\n'
        'call.argtypes = []\n'
        'value = call()\n'
    )
    (tmp_path / "client.pymodule").write_text(json.dumps({
        "name": "client", "root": "scripts", "packages": ["native_client"],
        "dependencies": ["probe"]
    }))
    runtime = runtime_module.ProjectModulesRuntime(use_project_venv=False)
    monkeypatch.setattr(runtime_module, "_instance", runtime)
    project = _NativeProject(runtime, artifact, source / "probe.cpp", build_marker, probe_binaries)
    try:
        project.publish(11)
        assert runtime.load_project(tmp_path), runtime.last_error
        yield project
    finally:
        assert runtime.close()


@contextmanager
def _cpp_runtime(root, env=None):
    runtime = ModuleRuntime()
    if env is not None:
        runtime.set_environment(env)
    runtime.register_cpp_backend(CppModuleBackend())
    try:
        assert runtime.discover(str(root)), runtime.last_error
        yield runtime
    finally:
        runtime.clear_callbacks()
        runtime.shutdown()


@pytest.mark.parametrize("fail_first", [False, True])
def test_native_project_build_excludes_other_processes(tmp_path, probe_binaries, fail_first):
    root = tmp_path
    ready = root / "started"
    release = root / "release"
    (root / "complete").write_bytes(probe_binaries[11])
    (root / "probe.module").write_text(json.dumps({
        "name": "probe", "build": {
            "output": _PROBE,
            "command": "cmake -P delayed.cmake",
            "clean_command": "cmake -E touch cleaned",
        },
    }))
    (root / "delayed.cmake").write_text("""
file(APPEND calls "x")
if(EXISTS started AND NOT EXISTS release)
    message(FATAL_ERROR "concurrent build")
endif()
file(TOUCH started)
foreach(step RANGE 300)
    if(EXISTS release)
        break()
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.1)
endforeach()
if(NOT EXISTS release)
    message(FATAL_ERROR "test timed out")
endif()
if(EXISTS fail)
    file(WRITE "@output@" "incomplete")
    message(FATAL_ERROR "interrupted after write")
endif()
configure_file(complete "@output@" COPYONLY)
""".replace("@output@", _PROBE))
    if fail_first:
        (root / "fail").touch()
    worker = """
import sys
from termin_modules import CppModuleBackend, ModuleEnvironment, ModuleRuntime
env = ModuleEnvironment()
env.sdk_prefix = sys.argv[1]
runtime = ModuleRuntime()
runtime.set_environment(env)
runtime.register_cpp_backend(CppModuleBackend())
try:
    assert runtime.discover("."), runtime.last_error
    loaded = runtime.load_module("probe")
    if not loaded:
        print(runtime.last_error)
    sys.exit(0 if loaded else 1)
finally:
    runtime.shutdown()
"""
    env = ModuleEnvironment()
    env.sdk_prefix = str(find_sdk())
    with _cpp_runtime(root, env) as other:
        with subprocess.Popen([sys.executable, "-c", worker, str(find_sdk())], cwd=root,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as process:
            try:
                deadline = time.monotonic() + 20
                while not ready.exists() and process.poll() is None and time.monotonic() < deadline:
                    time.sleep(0.02)
                assert ready.exists(), process.stdout.read() if process.poll() is not None else "start timeout"
                for action in (other.load_module, other.build_module, other.clean_module):
                    assert not action("probe")
                    assert "busy" in other.last_error and "probe" in other.last_error
                assert not (root / "cleaned").exists()
                assert (root / "calls").read_text() == "x"
            finally:
                release.touch()
                output, _ = process.communicate(timeout=30)
        assert process.returncode == int(fail_first), output
        if fail_first:
            assert "Build command failed" in output
            (root / "fail").unlink()
            assert other.needs_rebuild("probe")
        assert other.load_module("probe"), other.last_error
        assert (root / "calls").read_text() == ("xx" if fail_first else "x")
        assert not other.needs_rebuild("probe")


@pytest.fixture
def command_project(tmp_path: Path):
    root = tmp_path / "module's build & clean"
    root.mkdir()
    (root / "probe.module").write_text(json.dumps({
        "name": "probe",
        "build": {
            "command": "cmake -P first.cmake && cmake -P second.cmake",
            "clean_command": "cmake -P clean.cmake",
            "output": "built",
        },
    }))
    (root / "first.cmake").write_text(
        'message("first diagnostic")\nfile(WRITE "configured" "$ENV{CMAKE_PREFIX_PATH}")\n'
    )
    (root / "second.cmake").write_text(
        'message("second diagnostic")\nfile(WRITE "built" "$ENV{CMAKE_PREFIX_PATH}")\n'
    )
    (root / "clean.cmake").write_text('message("clean diagnostic")\nfile(REMOVE "built")\n')
    env = ModuleEnvironment()
    env.cmake_prefix_path = str(root / "test SDK")
    with _cpp_runtime(root, env) as runtime:
        yield root, runtime


def test_module_shell_owns_working_directory_and_captures_every_step(command_project):
    root, runtime = command_project
    original = Path.cwd()
    lines = []
    runtime.set_build_output_callback(lambda name, line: lines.append((name, line, Path.cwd())))
    assert runtime.build_module("probe"), runtime.last_error
    assert (root / "configured").read_text() == (root / "built").read_text() == str(root / "test SDK")
    assert runtime.clean_module("probe"), runtime.last_error
    assert not (root / "built").exists()
    assert lines == [("probe", f"{phase} diagnostic", original) for phase in ("first", "second", "clean")]


def test_module_callback_failure_waits_for_command_and_allows_retry(command_project):
    root, runtime = command_project
    original = Path.cwd()
    calls = []
    # More than a pipe can hold. The child must finish even after the
    # listener rejects the first line and stops consuming diagnostics.
    (root / "second.cmake").write_text(
        'string(REPEAT "x" 262144 payload)\nmessage("${payload}")\nfile(WRITE "built" "done")\n'
    )

    def fail(name, line):
        calls.append((name, line))
        raise ValueError("injected build listener failure")

    runtime.set_build_output_callback(fail)
    with pytest.raises(ValueError, match="injected build listener failure"):
        runtime.build_module("probe")
    assert Path.cwd() == original
    assert calls == [("probe", "first diagnostic")]
    assert (root / "built").is_file()
    assert runtime.needs_rebuild("probe")
    runtime.clear_callbacks()
    assert runtime.build_module("probe"), runtime.last_error
    assert not runtime.needs_rebuild("probe")


def test_module_output_delivers_whole_lines_across_pipe_reads(command_project):
    root, runtime = command_project
    line = "x" * 8193
    (root / "first.cmake").write_text(f'message("{line}")\n')
    (root / "second.cmake").write_text(
        'execute_process(COMMAND "${CMAKE_COMMAND}" -E echo_append "last partial line")\n'
        'file(WRITE "built" "done")\n'
    )
    lines = []
    runtime.set_build_output_callback(lambda name, text: lines.append(text))
    assert runtime.build_module("probe"), runtime.last_error
    assert lines == [line, "last partial line"]


def test_module_failure_reports_actual_exit_code(command_project):
    root, runtime = command_project
    (root / "first.cmake").write_text('message(FATAL_ERROR "first command failed")\n')
    assert not runtime.build_module("probe")
    assert "Build command failed with exit code 1" in runtime.last_error
    assert "first command failed" in runtime.list()[0].diagnostics
    assert not (root / "built").exists()


def test_native_sdk_layout_change_with_older_headers(tmp_path):
    sdk = find_sdk()
    assert sdk is not None
    prefix = tmp_path / "sdk"
    include = prefix / "include"
    shutil.copytree(sdk / "include" / "termin_modules", include / "termin_modules")
    if sys.platform == "win32":
        (prefix / "bin").mkdir()
        shutil.copy2(sdk / "bin" / "termin_module_native_validator.exe", prefix / "bin")
    else:
        (prefix / "bin").symlink_to(sdk / "bin", target_is_directory=True)
    install = Path(__file__).resolve().parents[3] / "cmake" / "InstallModuleSdkId.cmake"
    header = include / "base.hpp"
    identity = include / "termin_modules" / "sdk_header_id.h"

    def install_headers(bases):
        header.write_text(
            "struct Extra { virtual ~Extra() = default; int field; };\n"
            f"struct Base {bases} {{ virtual int value() const = 0; }};\n"
        )
        subprocess.run(["cmake", f"-DCMAKE_INSTALL_PREFIX={prefix}", "-P", str(install)], check=True)
        for path in (header, identity):
            os.utime(path, (1000000000, 1000000000))
        return identity.read_bytes()

    project = tmp_path / "game"
    project.mkdir()
    trace = tmp_path / "opened.txt"
    (project / "probe.cpp").write_text(
        '#include <termin_modules/native_module_abi.h>\n#include <base.hpp>\n#include <fstream>\n'
        'struct Derived : Base { int value() const override { return sizeof(Base); } };\n'
        # Executed even if only the standalone validator opens the library.
        'struct Open { Open() { std::ofstream(R"(' + trace.as_posix() + ')", std::ios::app)'
        ' << Derived().value() << "\\n"; } } opened;\n'
        'static int32_t init(const termin_native_module_host_v1*, termin_native_module_error*) { return 0; }\n'
        'TERMIN_NATIVE_MODULE_DESCRIPTOR_V1("probe", "1", "test", 0, init, init);\n'
    )
    (project / "CMakeLists.txt").write_text(
        'cmake_minimum_required(VERSION 3.16)\nproject(probe LANGUAGES CXX)\n'
        'add_library(probe SHARED probe.cpp)\n'
        f'target_include_directories(probe PRIVATE "{include.as_posix()}" "{sdk.as_posix()}/include")\n'
        'set_target_properties(probe PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY_RELEASE "." '
        'RUNTIME_OUTPUT_DIRECTORY_RELEASE ".")\n'
    )
    build = {"output": "build/" + _PROBE,
             "command": "cmake -S . -B build && cmake --build build --config Release"}
    descriptor = project / "probe.module"

    def discover():
        descriptor.write_text(json.dumps({"name": "probe", "build": build}))
        os.utime(descriptor, (1000000000, 1000000000))
        env = ModuleEnvironment()
        env.sdk_prefix = str(prefix)
        return _cpp_runtime(project, env)

    old_id = install_headers("")
    with discover() as runtime:
        assert runtime.load_module("probe"), runtime.last_error
        assert runtime.unload_module("probe"), runtime.last_error
        assert install_headers("") == old_id
        assert not runtime.needs_rebuild("probe")
        artifact = project / build["output"]
        built_at = artifact.stat().st_mtime_ns
        assert runtime.load_module("probe"), runtime.last_error
        assert runtime.unload_module("probe"), runtime.last_error
        assert artifact.stat().st_mtime_ns == built_at
        previous = trace.read_text()
        assert install_headers(": Extra") != old_id
        assert runtime.needs_rebuild("probe")
        assert not runtime.load_module("probe")
        assert "SDK header mismatch" in runtime.last_error
        assert trace.read_text() == previous

    command = build.pop("command")
    with discover() as runtime:
        assert not runtime.load_module("probe")
        assert "SDK header mismatch" in runtime.last_error
        assert trace.read_text() == previous

    build.update(command=command, clean_command="cmake -E rm -rf build")
    with discover() as runtime:
        assert runtime.load_module("probe"), runtime.last_error
        assert trace.read_text().splitlines()[-1] != previous.splitlines()[-1]
        assert not runtime.needs_rebuild("probe")
        assert runtime.unload_module("probe"), runtime.last_error
        identity.unlink()
        assert not runtime.load_module("probe")
        assert "Missing SDK header identity" in runtime.last_error


def test_relative_discovery_ignores_absolute_generated_header(tmp_path, monkeypatch):
    monkeypatch.chdir(tmp_path)
    header = tmp_path / "generated.hpp"
    (tmp_path / "probe.module").write_text(json.dumps({
        "name": "probe", "build": {
            "output": "probe.bin",
            "additional_outputs": [str(header)],
            "command": "cmake -E touch probe.bin generated.hpp",
        },
    }), encoding="utf-8")
    with _cpp_runtime(".") as runtime:
        assert runtime.build_module("probe"), runtime.last_error
        future = header.stat().st_mtime + 60
        os.utime(header, (future, future))
        assert not runtime.needs_rebuild("probe")


def test_native_additional_outputs_survive_partial_build_and_worker_warmup(native_project):
    runtime = native_project.runtime
    root = native_project.artifact.parent
    descriptor = root / "probe.module"
    config = json.loads(descriptor.read_text())
    config["build"]["additional_outputs"] = [
        "python/_${name}${python_ext_suffix}",
        "generated/probe.hpp",
    ]
    descriptor.write_text(json.dumps(config), encoding="utf-8")
    suffix = sysconfig.get_config_var("EXT_SUFFIX")
    extension = root / "python" / f"_probe{suffix}"
    header = root / "generated" / "probe.hpp"
    (root / "runtime-build.cmake").write_text(
        'file(APPEND "runtime-build.marker" "built\\n")\n'
        f'file(WRITE "python/_probe{suffix}" "extension")\n'
        'file(WRITE "generated/probe.hpp" "// generated")\n'
        'message(STATUS "companions ready")\n',
        encoding="utf-8",
    )
    primary_time = native_project.artifact.stat().st_mtime_ns
    assert runtime.needs_rebuild("probe")
    assert runtime.find("probe").native_additional_outputs == [extension, header]
    assert runtime.prepare_module_artifacts(), runtime.last_error
    assert extension.is_file() and header.is_file()
    assert native_project.artifact.stat().st_mtime_ns == primary_time
    for generated in (extension, header, native_project.artifact):
        assert runtime.mark_modules_dirty_for_path(generated) == []
    assert not runtime.needs_rebuild("probe")
    assert runtime.load_project(root), runtime.last_error
    assert native_project.build_marker.read_text().splitlines() == ["built"]

    extension.unlink()
    assert runtime.changed_modules() == ["probe"]
    assert runtime.prepare_changed_modules_for_play(), runtime.last_error
    assert extension.is_file()
    assert not runtime.needs_rebuild("probe")
    assert native_project.build_marker.read_text().splitlines() == ["built", "built"]

    # A watcher notification arriving during the build belongs to the next one.
    def observe_edit(module_id, line):
        if "companions ready" in line:
            runtime.mark_inputs_changed(module_id)

    runtime.add_build_output_listener(observe_edit)
    try:
        assert runtime.build_module("probe"), runtime.last_error
    finally:
        runtime.remove_build_output_listener(observe_edit)
    assert runtime.needs_rebuild("probe")
    assert runtime.build_module("probe"), runtime.last_error
    assert not runtime.needs_rebuild("probe")


def test_packaged_bindings_do_not_outlive_their_session(native_project, monkeypatch):
    owner = native_project.runtime
    with pytest.raises(RuntimeError, match="already active"):
        runtime_module._install_packaged_modules()
    monkeypatch.setattr(runtime_module, "_instance", None)
    assert owner.unload_module("client")
    previous = None
    for version in (11, 22):
        if previous is not None:
            native_project.publish(version)
            assert owner.load_module("probe"), owner.last_error

        session = runtime_module._install_packaged_modules()
        try:
            assert runtime_module.get_project_modules_runtime() is session
            assert runtime_module._instance is None
            assert "shutdown" not in dir(session)
            assert "close" not in dir(session)
            with pytest.raises(RuntimeError, match="already active"):
                runtime_module._install_packaged_modules()
            with pytest.raises(RuntimeError, match="Native module is not loaded"):
                session.bind_native_library("probe")

            # The process test covers capsule transport. Here use a real generation
            # from the fixture's owner so both sessions run in the same interpreter.
            session._symbols["probe"] = owner.native_symbols("probe")
            symbols = session.native_symbols("probe")
            assert isinstance(symbols, NativeModuleSymbols) and symbols.valid
            api = session.bind_native_library("probe")
            call = api.probe_value
            call.argtypes = []
            assert call() == version
            if previous is not None:
                previous_session, previous_call = previous
                with pytest.raises(RuntimeError, match="session has ended"):
                    previous_session.bind_native_library("probe")
                with pytest.raises(RuntimeError, match="session has ended"):
                    previous_session.native_symbols("probe")
                with pytest.raises(RuntimeError, match="has been unloaded"):
                    previous_call()
            assert owner.unload_module("probe"), owner.last_error
            assert not api.valid
            assert not symbols.valid
            with pytest.raises(RuntimeError, match="has been unloaded"):
                symbols.acquire("probe_value")
            with pytest.raises(RuntimeError, match="Native module is not loaded"):
                session.bind_native_library("probe")
            with pytest.raises(RuntimeError, match="has been unloaded"):
                call()
        finally:
            session._detach()
        previous = session, call


def test_native_call_reuses_prototype_until_signature_changes(native_project):
    value = native_project.runtime.bind_native_library("probe").probe_value
    with patch("ctypes.PYFUNCTYPE", wraps=ctypes.PYFUNCTYPE) as factory:
        for _ in range(2):
            value.argtypes = []
            assert value() == 11
        factory.assert_called_once_with(ctypes.c_int)

        value.restype = None
        assert value() is None
        factory.assert_called_with(None)

        # A caller can also edit the argument list in place. Invalid signatures
        # must fail during prototype construction, before calling native code.
        value.argtypes.append(object())
        with pytest.raises(TypeError):
            value()
        value.argtypes.clear()
        assert value() is None


def _assert_reloaded(previous, version):
    current = sys.modules["native_client"]
    assert current is not previous
    assert current.value == current.call() == version
    assert not previous.api.valid
    with pytest.raises(RuntimeError, match="has been unloaded"):
        previous.call()
    return current


def _prepare_play(project, previous, version, *, built):
    runtime = project.runtime
    assert runtime.prepare_changed_modules_for_play(), runtime.last_error
    assert runtime.dirty_modules() == {}
    assert runtime.changed_modules() == []
    if built:
        assert project.build_marker.read_text().splitlines() == ["built"]
    else:
        assert not project.build_marker.exists()
    _assert_reloaded(previous, version)


def test_native_binding_follows_dependency_reload(native_project):
    runtime = native_project.runtime
    artifact = native_project.artifact
    first = current = sys.modules["native_client"]
    assert first.value == first.call() == 11
    with pytest.raises(RuntimeError, match="Native symbol not found"):
        _ = first.api.missing_symbol
    with pytest.raises(RuntimeError, match="Native module is not loaded"):
        runtime.bind_native_library("client")

    for version in (22, 33):
        native_project.publish(version)
        assert runtime.reload_module("probe"), runtime.last_error
        current = _assert_reloaded(current, version)
        if sys.platform == "linux":
            maps = Path("/proc/self/maps").read_text()
            assert str(artifact) not in maps
            # One executable generation, even with old Python references held.
            assert sum("r-xp" in line and artifact.name in line for line in maps.splitlines()) == 1

    # A native call may be active on another free-threaded Python thread.
    call = runtime.native_symbols("probe").acquire("probe_value")
    try:
        assert runtime._runtime.unload_module("client")
        assert not runtime._runtime.unload_module("probe")
        assert "active bound calls" in runtime._runtime.last_error
    finally:
        call.release()
    assert runtime._runtime.unload_module("probe")
    assert not current.api.valid
    with pytest.raises(RuntimeError, match="has been unloaded"):
        current.call()


def test_explicit_native_commands_run_with_unchanged_artifact(native_project):
    runtime = native_project.runtime
    client = sys.modules["native_client"]

    # Entering Play twice, even after touching identical output, keeps bindings alive.
    assert runtime.prepare_changed_modules_for_play(), runtime.last_error
    assert sys.modules["native_client"] is client
    os.utime(native_project.artifact, None)
    assert not runtime.needs_reload("probe")
    assert runtime.changed_modules() == []
    assert runtime.prepare_changed_modules_for_play(), runtime.last_error
    assert sys.modules["native_client"] is client
    assert client.call() == 11
    assert not native_project.build_marker.exists()

    for count in (1, 2):
        assert runtime.build_module("probe"), runtime.last_error
        assert native_project.build_marker.read_text().splitlines() == ["built"] * count
        assert sys.modules["native_client"] is client
        assert client.call() == 11
        assert runtime.changed_modules() == []

    assert runtime.reload_module("probe"), runtime.last_error
    _assert_reloaded(client, 11)
    assert native_project.build_marker.read_text().splitlines() == ["built", "built"]
    assert runtime.changed_modules() == []


@pytest.mark.parametrize("change", ["replacement", "preserved_timestamp", "observed_edit"])
def test_external_native_build_is_loaded_before_play(native_project, change):
    runtime = native_project.runtime
    client = sys.modules["native_client"]
    assert client.value == client.call() == 11
    assert runtime.changed_modules() == []
    if change == "observed_edit":
        native_project.source.write_text(_probe_source(22))
        assert runtime.mark_modules_dirty_for_path(native_project.source) == ["probe"]
        assert runtime.needs_rebuild("probe")

    before = {path: path.stat() for path in (native_project.source, native_project.artifact)}
    native_project.publish(22)
    if change == "preserved_timestamp":
        # Neither mtime nor size identifies the executable generation in memory.
        for path, stat in before.items():
            os.utime(path, ns=(stat.st_atime_ns, stat.st_mtime_ns))

    assert list(runtime.dirty_modules()) == (["probe"] if change == "observed_edit" else [])
    assert not runtime.needs_rebuild("probe")
    assert runtime.needs_reload("probe")
    assert runtime.changed_modules() == ["probe"]
    _prepare_play(native_project, client, 22, built=False)


def test_failed_external_native_reload_remains_pending(native_project):
    runtime = native_project.runtime
    client = sys.modules["native_client"]
    native_project.artifact.write_bytes(b"not a shared library")
    assert runtime.dirty_modules() == {}
    assert not runtime.needs_rebuild("probe")
    assert runtime.needs_reload("probe")
    assert not runtime.prepare_changed_modules_for_play()
    assert runtime.last_error
    assert runtime.find("probe").state == ModuleState.Failed
    assert runtime.needs_reload("probe")
    assert "probe" in runtime.changed_modules()
    assert not client.api.valid
    assert not native_project.build_marker.exists()

    native_project.publish(22)
    _prepare_play(native_project, client, 22, built=False)


@pytest.mark.parametrize("change", ["deleted", "preserved_timestamp"])
def test_dirty_native_source_still_builds_before_play(native_project, change):
    runtime = native_project.runtime
    source = native_project.source
    if change == "deleted":
        source.unlink()
    else:
        before = source.stat()
        source.write_text(_probe_source(22))
        os.utime(source, ns=(before.st_atime_ns, before.st_mtime_ns))
    assert runtime.mark_modules_dirty_for_path(source) == ["probe"]
    assert runtime.needs_rebuild("probe")
    _prepare_play(native_project, sys.modules["native_client"], 11, built=True)


@pytest.mark.parametrize("isolated", [False, True], ids=["on-play", "worker"])
def test_failed_build_keeps_deleted_source_change_pending(native_project, isolated):
    runtime = native_project.runtime
    client = sys.modules["native_client"]

    def assert_live_generation():
        assert runtime.find("probe").state == ModuleState.Loaded
        assert runtime.find("client").state == ModuleState.Loaded
        assert sys.modules["native_client"] is client
        assert client.api.valid
        assert client.call() == 11

    # Keep every remaining input's mtime unchanged. Only the watcher saw the deletion.
    script = native_project.artifact.parent / "runtime-build.cmake"
    original = script.read_text()
    before = script.stat()
    script.write_text('message(FATAL_ERROR "deliberate build failure")\n')
    os.utime(script, ns=(before.st_atime_ns, before.st_mtime_ns))
    native_project.source.unlink()
    assert runtime.mark_modules_dirty_for_path(native_project.source) == ["probe"]
    assert runtime.needs_rebuild("probe")

    attempt = runtime.prepare_module_artifacts if isolated else runtime.prepare_changed_modules_for_play
    assert not attempt()
    assert runtime.last_error
    if isolated:
        assert_live_generation()
    else:
        assert runtime.find("probe").state == ModuleState.Failed
    assert "probe" in runtime.dirty_modules()
    assert "probe" in runtime.changed_modules()
    assert runtime.needs_rebuild("probe")
    assert not native_project.build_marker.exists()

    script.write_text(original)
    os.utime(script, ns=(before.st_atime_ns, before.st_mtime_ns))
    assert runtime.needs_rebuild("probe")
    if isolated:
        assert runtime.prepare_module_artifacts(), runtime.last_error
        assert native_project.build_marker.read_text().splitlines() == ["built"]
        assert not runtime.needs_rebuild("probe")
        assert_live_generation()
    _prepare_play(native_project, client, 11, built=True)

from __future__ import annotations

import ctypes
import os
import sys
import threading
import types
from pathlib import Path
from textwrap import dedent
from unittest.mock import Mock

import pytest

from termin.project_modules.runtime import ProjectModulesRuntime
from termin_modules import (
    ModuleEnvironment,
    ModuleRuntime,
    PythonModuleBackend,
    module_context,
)


def _write_module(
    project: Path, source: str = "VALUE = 42\n", *, owner="sample",
    package="sample_module", scripts="Scripts", extra_packages=(),
) -> Path:
    init = project.joinpath(scripts, *package.split("."), "__init__.py")
    init.parent.mkdir(parents=True, exist_ok=True)
    init.write_text(dedent(source), encoding="utf-8")
    packages = ", ".join((package, *extra_packages))
    (project / f"{owner}.pymodule").write_text(
        f"name: {owner}\nroot: {scripts}\npackages: [{packages}]\n", encoding="utf-8",
    )
    return init


@pytest.fixture
def runtime():
    """Exercise module lifecycle independently from environment provisioning."""
    host = ProjectModulesRuntime(use_project_venv=False)
    yield host
    assert host.close(), host.last_error


@pytest.mark.skipif(sys.platform != "linux", reason="Linux ELF module search paths")
def test_source_host_provides_runtime_api_before_shadow_module_load(runtime):
    # RTLD_NOLOAD only succeeds if the host already supplies this SONAME.
    ctypes.CDLL("libtermin_runtime.so", mode=os.RTLD_NOLOAD)


def test_live_scene_sync_uses_runtime_instance_registry_without_scene_manager(runtime):
    assert not runtime.sync_live_scenes
    runtime.set_sync_live_scenes(True)
    assert runtime.sync_live_scenes


def test_explicit_scene_manager_enables_live_scene_sync():
    from termin.engine import SceneManager

    with ProjectModulesRuntime(scene_manager=SceneManager()) as runtime:
        assert runtime.sync_live_scenes


@pytest.fixture
def player_components():
    import termin.bootstrap
    from termin.scene import ComponentRegistry

    termin.bootstrap.bootstrap_player()
    try:
        yield ComponentRegistry.instance()
    finally:
        termin.bootstrap.shutdown_player()


def test_reload_replaces_component_and_controller_owned_by_the_same_module(tmp_path, player_components):
    from termin.engine._engine_native import _world_controller_type_info

    def write_version(version):
        _write_module(tmp_path, f"""
            from termin.scene import PythonComponent
            from termin.engine import WorldController

            class OwnedLifecycleComponent(PythonComponent):
                version = {version}

            class OwnedGameDirector(WorldController):
                version = {version}
                def start(self, context): pass
                def stop(self, context): pass
        """)

    def published_classes(version):
        module = sys.modules["sample_module"]
        component, controller = module.OwnedLifecycleComponent, module.OwnedGameDirector
        assert player_components.get_class("OwnedLifecycleComponent") is component
        info = _world_controller_type_info("OwnedGameDirector")
        assert info["owner"] == "sample"
        assert info["python_class"] is controller
        assert component.version == controller.version == version
        return component, controller

    with ProjectModulesRuntime(use_project_venv=False) as runtime:
        write_version(1)
        assert runtime.load_project(tmp_path)
        component, controller = published_classes(1)

        write_version(2)
        assert runtime.reload_module("sample")
        new_component, new_controller = published_classes(2)
        assert new_component is not component
        assert new_controller is not controller

        assert runtime.unload_module("sample")
        assert not player_components.has("OwnedLifecycleComponent")
        assert _world_controller_type_info("OwnedGameDirector") is None
        assert "sample_module" not in sys.modules


def test_partial_python_import_rolls_back_submodules_and_world_controller(tmp_path, runtime):
    from termin.engine import list_python_world_controller_owner
    from termin.engine._engine_native import _world_controller_type_info

    source = _write_module(tmp_path, """
        from . import child
        from termin.engine import WorldController

        class BrokenGameDirector(WorldController):
            def start(self, context): pass
            def stop(self, context): pass
        raise RuntimeError("injected application import failure")
    """, owner="broken-application", package="broken_application")
    source.with_name("child.py").write_text("VALUE = 42\n", encoding="utf-8")

    assert not runtime.load_project(tmp_path)
    assert "injected application import failure" in runtime.last_error
    assert _world_controller_type_info("BrokenGameDirector") is None
    assert list_python_world_controller_owner("broken-application") == []
    assert "broken_application" not in sys.modules
    assert "broken_application.child" not in sys.modules


def test_pymodule_rejected_descriptor_commit_leaves_no_partial_facets(tmp_path, player_components):
    from termin.inspect import InspectRegistry
    from termin.scene import PythonComponent, publish_python_component

    class ModuleCommitCollisionComponent(PythonComponent):
        pass

    _write_module(tmp_path, """
        from termin.scene import PythonComponent
        class PartialCommitProbeComponent(PythonComponent): pass
        class ModuleCommitCollisionComponent(PythonComponent): pass
    """)
    publish_python_component(ModuleCommitCollisionComponent, owner="existing-test-owner")
    try:
        with ProjectModulesRuntime(use_project_venv=False) as runtime:
            assert not runtime.load_project(tmp_path)
            assert player_components.get_class("ModuleCommitCollisionComponent") is ModuleCommitCollisionComponent
            assert not player_components.has("PartialCommitProbeComponent")
            assert not InspectRegistry.instance().has_type("PartialCommitProbeComponent")
            assert "sample_module" not in sys.modules
    finally:
        player_components.unregister_python("ModuleCommitCollisionComponent")


def test_python_session_paths_survive_module_unload_and_reload(tmp_path, runtime):
    source = _write_module(tmp_path)
    _write_module(tmp_path, owner="second", package="second_module", scripts="SecondScripts")
    paths = [str((tmp_path / name).resolve()) for name in ("Scripts", "SecondScripts")]

    assert runtime.load_project(tmp_path)
    assert all(sys.path.count(path) == 1 for path in paths)
    assert runtime.unload_module("sample")
    assert all(sys.path.count(path) == 1 for path in paths)

    assert runtime.load_module("sample")
    old_module = sys.modules["sample_module"]
    assert old_module.VALUE == 42
    source.write_text("VALUE = 840\n", encoding="utf-8")
    assert runtime.reload_module("sample")
    assert sys.modules["sample_module"] is not old_module
    assert sys.modules["sample_module"].VALUE == 840
    assert old_module.VALUE == 42
    assert all(sys.path.count(path) == 1 for path in paths)

    assert runtime.close()
    assert runtime.closed
    assert all(path not in sys.path for path in paths)
    assert "sample_module" not in sys.modules
    assert "second_module" not in sys.modules
    assert not (tmp_path / ".venv").exists()


@pytest.mark.parametrize("existing", ["neither", "path", "package"])
def test_failed_load_and_unload_release_only_session_owned_imports(tmp_path, monkeypatch, existing):
    source_path = str((tmp_path / "Scripts").resolve())
    _write_module(tmp_path, extra_packages=("missing_sample_module",))
    if existing != "neither":
        monkeypatch.syspath_prepend(source_path)
    original = __import__("sample_module") if existing == "package" else None
    original_count = sys.path.count(source_path)

    def check_package():
        if original is None:
            assert "sample_module" not in sys.modules
        else:
            assert sys.modules["sample_module"] is original

    try:
        with ProjectModulesRuntime(use_project_venv=False) as runtime:
            assert not runtime.load_project(tmp_path)
            assert "missing_sample_module" in runtime.last_error
            check_package()
            assert sys.path.count(source_path) == 1
        assert sys.path.count(source_path) == original_count
        check_package()

        _write_module(tmp_path)
        with ProjectModulesRuntime(use_project_venv=False) as runtime:
            assert runtime.load_project(tmp_path)
            assert sys.path.count(source_path) == 1
            assert runtime.unload_module("sample")
            check_package()
        assert sys.path.count(source_path) == original_count
        check_package()
    finally:
        sys.modules.pop("sample_module", None)


def test_repeated_project_runtimes_own_independent_path_lifecycles(tmp_path: Path) -> None:
    _write_module(tmp_path)
    source_path = str((tmp_path / "Scripts").resolve())

    for _ in range(2):
        with ProjectModulesRuntime() as runtime:
            assert runtime.load_project(tmp_path)
            assert sys.path.count(source_path) == 1
        assert runtime.closed
        assert source_path not in sys.path
        assert "sample_module" not in sys.modules

    venv_python = tmp_path / ".venv" / (
        "Scripts/python.exe" if sys.platform == "win32" else "bin/python"
    )
    assert venv_python.is_file()


def test_python_environment_setup_failure_prevents_import_and_leaves_no_paths(
    tmp_path: Path,
) -> None:
    _write_module(tmp_path)
    incomplete_venv = tmp_path / ".venv"
    incomplete_venv.mkdir()
    environment = ModuleEnvironment()
    environment.python_executable = sys.executable
    environment.project_root = str(tmp_path)
    environment.project_venv_path = str(incomplete_venv)
    environment.use_project_venv = True

    runtime = ModuleRuntime()
    runtime.set_environment(environment)
    runtime.register_python_backend(PythonModuleBackend())

    try:
        assert not runtime.discover(tmp_path)
        assert "Project venv is incomplete" in runtime.last_error
        assert str((tmp_path / "Scripts").resolve()) not in sys.path
        assert "sample_module" not in sys.modules
    finally:
        assert runtime.shutdown()


def test_overlapping_python_package_claims_fail_before_import(tmp_path, runtime):
    _write_module(tmp_path, owner="first", package="shared_package")
    _write_module(tmp_path, owner="second", package="shared_package.child")
    assert not runtime.load_project(tmp_path)
    assert "Python package namespace overlap" in runtime.last_error
    assert "first" in runtime.last_error and "second" in runtime.last_error
    assert "shared_package" not in sys.modules
    assert str((tmp_path / "Scripts").resolve()) not in sys.path


@pytest.mark.parametrize("failure", [None, "import", "commit"])
def test_python_frame_passes_follow_project_owner_transactions(tmp_path, runtime, monkeypatch, failure) -> None:
    from termin import render_framework
    from termin.inspect import _inspect_native
    from termin.render_framework import python_pass

    owner = "sample"
    first = "OwnedLifecycleAPass"
    second = "OwnedLifecycleBPass"
    python_pass.register_loaded_python_passes()

    def write_passes(version: int) -> None:
        _write_module(
            tmp_path,
            "from termin.render_framework import PythonFramePass, tc_pass_registry_has\n"
            f"class {first}(PythonFramePass):\n"
            f"    version = {version!r}\n"
            f"assert not tc_pass_registry_has({first!r})\n"
            f"class {second}({first}):\n"
            "    pass\n"
            f"assert not tc_pass_registry_has({second!r})\n"
            + ("raise RuntimeError('injected pass import failure')\n" if failure == "import" else ""),
        )

    def assert_removed() -> None:
        assert not render_framework.tc_pass_registry_has(first)
        assert not render_framework.tc_pass_registry_has(second)
        assert not python_pass.list_python_pass_owner(owner)
        assert not any(record["owner"] == owner for record in _inspect_native.runtime_type_registry_snapshot())
        assert "sample_module" not in sys.modules

    if failure == "commit":
        register_pass = python_pass.tc_pass_registry_register_python

        def fail_second_registration(name, *args):
            if name == second:
                assert render_framework.tc_pass_registry_has(first)
                return False
            return register_pass(name, *args)

        monkeypatch.setattr(python_pass, "tc_pass_registry_register_python", fail_second_registration)

    write_passes(1)
    if failure:
        assert not runtime.load_project(tmp_path)
        assert ("injected pass import failure" if failure == "import" else second) in runtime.last_error
        assert_removed()
        return

    assert runtime.load_project(tmp_path)
    original = render_framework.tc_pass_registry_get_class(first)
    assert original.version == 1
    assert render_framework.tc_pass_registry_has(second)

    write_passes(22)
    assert runtime.reload_module(owner)
    replacement = render_framework.tc_pass_registry_get_class(first)
    assert replacement is not original and replacement.version == 22

    with monkeypatch.context() as patch:
        patch.setattr(render_framework, "tc_pass_registry_unregister_python", lambda _name: False)
        assert not runtime.unload_module(owner)
        assert "refused owner unload" in runtime.last_error
        record = runtime.find(owner)
        assert record.state.name == "CleanupFailed"
        assert record.cleanup_phase.name == "BackendUnload"
        assert "sample_module" in sys.modules
        assert render_framework.tc_pass_registry_has(first)

    assert runtime.unload_module(owner)
    assert_removed()


def test_unload_preserves_replaced_sys_modules_mapping(tmp_path, runtime):
    _write_module(tmp_path)
    assert runtime.load_project(tmp_path)
    replacement = types.ModuleType("sample_module")
    sys.modules["sample_module"] = replacement
    try:
        assert runtime.unload_module("sample")
        assert sys.modules["sample_module"] is replacement
        assert runtime.close()
        assert sys.modules["sample_module"] is replacement
    finally:
        sys.modules.pop("sample_module", None)


def test_loading_new_descriptor_rebuilds_runtime_without_orphaning_handles(tmp_path, runtime):
    _write_module(tmp_path)
    assert runtime.load_project(tmp_path)
    _write_module(tmp_path, owner="second", package="second_module")
    assert runtime.load_descriptor(tmp_path / "second.pymodule")
    for name in ("sample", "second"):
        assert runtime.find(name) is not None
        assert f"{name}_module" in sys.modules
    assert runtime.close()
    assert "sample_module" not in sys.modules
    assert "second_module" not in sys.modules


def test_invalid_descriptor_reload_keeps_module_loaded_and_dirty(tmp_path, runtime):
    _write_module(tmp_path)
    descriptor = tmp_path / "sample.pymodule"
    assert runtime.load_project(tmp_path)
    original = sys.modules["sample_module"]

    assert runtime.mark_modules_dirty_for_path(descriptor) == ["sample"]
    descriptor.write_text("name: sample\npackages: [\n", encoding="utf-8")
    assert not runtime.reload_dirty_modules()
    assert "sample" in runtime.dirty_modules()
    assert sys.modules["sample_module"] is original
    assert str(descriptor) in runtime.last_error

    _write_module(tmp_path)
    assert runtime.reload_dirty_modules()
    assert "sample" not in runtime.dirty_modules()
    assert sys.modules["sample_module"] is not original


@pytest.fixture
def register_participant(request):
    def register(identity, revoke, audit=lambda owner: (), **options):
        participant = module_context.OwnerContributionParticipant(identity, revoke, audit, **options)
        module_context.register_owner_contribution_participant(participant)
        request.addfinalizer(lambda: module_context.unregister_owner_contribution_participant(identity))

    return register


def test_partial_commit_cleanup_retries_only_unfinished_participants(register_participant):
    module_id = "owner_commit_probe"
    events = []

    def participant(identity, order):
        def commit(owner):
            assert owner == module_id
            events.append(f"commit:{identity}")
            if identity == "second":
                raise RuntimeError("injected commit failure")

        def revoke(owner):
            assert owner == module_id
            events.append(identity)
            if events.count(identity) == 1:
                raise RuntimeError(f"injected {identity} failure")

        register_participant(identity, revoke, commit=commit, cleanup_order=order)

    participant("first", 20)
    participant("second", 10)
    participant("third", 30)
    with module_context.module_registration_context(module_id, [module_id]):
        with pytest.raises(RuntimeError, match="injected commit failure"):
            module_context.publish_module_owner(module_id)
        assert events == ["commit:first", "commit:second"]
        events.clear()

        # Each participant fails once. Cleanup resumes at the failure,
        # in cleanup order, including the participant never reached by commit.
        expected = ["second", "second", "first", "first", "third", "third"]
        for index in (0, 2, 4):
            with pytest.raises(RuntimeError, match=f"injected {expected[index]} failure"):
                module_context.unregister_module_owner(module_id)
            assert events == expected[:index + 1]
        module_context.unregister_module_owner(module_id)
        assert events == expected


def test_each_builtin_owner_participant_failure_is_retryable(monkeypatch):
    owner = "builtin_owner_retry"
    for function in (
        "_unregister_python_component_classes",
        "_unregister_python_frame_pass_classes",
        "_unregister_python_kinds",
        "_commit_runtime_type_records",
        "_revoke_module_packages",
    ):
        package = f"{owner}_{function}"
        with module_context.module_registration_context(owner, [package]):
            failure = Mock(side_effect=RuntimeError(f"injected {function} failure"))
            with monkeypatch.context() as patch:
                patch.setattr(module_context, function, failure)
                with pytest.raises(RuntimeError, match=f"injected {function} failure"):
                    module_context.unregister_module_owner(owner)
                failure.assert_called_once_with(owner)
                assert module_context.owner_for_python_module(package) == owner

            module_context.unregister_module_owner(owner)
            assert module_context.owner_for_python_module(package) is None


def test_owner_contribution_audit_rejects_synthetic_leak_and_preserves_foreign_owner(register_participant):
    owner, foreign = "owner_audit_probe", "owner_audit_foreign"
    remaining = {"leaked"}
    revoke = Mock(return_value=[])
    register_participant("synthetic-leak-audit", revoke, lambda _: remaining)
    with (
        module_context.module_registration_context(owner, [owner]),
        module_context.module_registration_context(foreign, [foreign]),
    ):
        with pytest.raises(RuntimeError, match="synthetic-leak-audit.*leaked"):
            module_context.unregister_module_owner(owner)
        revoke.assert_called_once_with(owner)
        assert module_context.owner_for_python_module(foreign) == foreign
        remaining.clear()
        module_context.unregister_module_owner(owner)
        module_context.unregister_module_owner(owner)
        assert revoke.call_count == 2
        assert module_context.owner_for_python_module(foreign) == foreign


def test_package_owner_claims_are_explicit_and_cannot_be_overwritten():
    with (
        module_context.module_registration_context("outer", ["gameplay"]),
        module_context.module_registration_context("inner", ["gameplay.tools"]),
    ):
        assert module_context.owner_for_python_module("gameplay.player") == "outer"
        assert module_context.owner_for_python_module("gameplay.tools.editor") == "inner"
        with pytest.raises(RuntimeError, match="already owned by module 'outer'"):
            module_context.register_module_packages("intruder", ["gameplay"])
        assert module_context.owner_for_python_module("gameplay.player") == "outer"


def test_artifact_preparation_runs_isolated_from_live_runtime(tmp_path: Path) -> None:
    (tmp_path / "Game.terminproj").write_text("{}", encoding="utf-8")
    _write_module(tmp_path)
    with ProjectModulesRuntime() as runtime:
        assert runtime.discover_project(tmp_path)
        assert runtime.find("sample") is not None
        assert "sample_module" not in sys.modules

        result: list[bool] = []
        worker = threading.Thread(
            target=lambda: result.append(runtime.prepare_module_artifacts()),
            name="artifact-preparation-test",
        )
        worker.start()
        worker.join(timeout=20.0)

        assert not worker.is_alive()
        assert result == [True]
        assert runtime.prepare_module_artifacts(operation="build", module_id="sample")
        assert "sample_module" not in sys.modules
        record = runtime.find("sample")
        assert record is not None
        assert record.state.name == "Discovered"
    assert runtime.closed

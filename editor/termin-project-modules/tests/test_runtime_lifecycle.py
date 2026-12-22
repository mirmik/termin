from __future__ import annotations

import ctypes
import os
import sys
import threading
import types
from pathlib import Path

import pytest

from termin.project_modules.runtime import ProjectModulesRuntime
from termin_modules import (
    ModuleEnvironment,
    ModuleRuntime,
    PythonModuleBackend,
    module_context,
)


def _write_python_module(
    project_root: Path,
    *,
    packages: tuple[str, ...] = ("sample_module",),
) -> Path:
    source_root = project_root / "Scripts"
    package = source_root / "sample_module"
    package.mkdir(parents=True)
    (package / "__init__.py").write_text("VALUE = 42\n", encoding="utf-8")
    descriptor = project_root / "sample.pymodule"
    package_list = ", ".join(packages)
    descriptor.write_text(
        "name: sample\n"
        "root: Scripts\n"
        f"packages: [{package_list}]\n",
        encoding="utf-8",
    )
    return source_root


def _runtime_without_project_venv() -> ProjectModulesRuntime:
    """Exercise module lifecycle independently from environment provisioning."""
    return ProjectModulesRuntime(use_project_venv=False)


@pytest.mark.skipif(sys.platform != "linux", reason="Linux ELF module search paths")
def test_source_host_provides_runtime_api_before_shadow_module_load() -> None:
    runtime = _runtime_without_project_venv()
    try:
        # RTLD_NOLOAD only succeeds if the host already supplies this SONAME.
        ctypes.CDLL("libtermin_runtime.so", mode=os.RTLD_NOLOAD)
    finally:
        assert runtime.close()


def test_live_scene_sync_uses_runtime_instance_registry_without_scene_manager() -> None:
    runtime = _runtime_without_project_venv()
    try:
        assert not runtime.sync_live_scenes
        runtime.set_sync_live_scenes(True)
        assert runtime.sync_live_scenes
    finally:
        runtime.close()


def test_explicit_scene_manager_enables_live_scene_sync() -> None:
    from termin.engine import SceneManager

    manager = SceneManager()
    runtime = ProjectModulesRuntime(scene_manager=manager)
    try:
        assert runtime.sync_live_scenes
    finally:
        runtime.close()


def test_project_runtime_close_removes_python_modules_and_paths(tmp_path: Path) -> None:
    source_root = _write_python_module(tmp_path)
    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)

    assert runtime.load_project(tmp_path)
    assert "sample_module" in sys.modules
    assert str(source_root.resolve()) in sys.path

    assert runtime.close()
    assert runtime.closed
    assert "sample_module" not in sys.modules
    assert str(source_root.resolve()) not in sys.path
    assert not (tmp_path / ".venv").exists()


def test_pymodule_component_uses_owner_load_reload_unload_protocol(tmp_path: Path) -> None:
    import termin.bootstrap
    from termin.scene import ComponentRegistry

    termin.bootstrap.bootstrap_player()

    source_root = tmp_path / "Scripts"
    package = source_root / "owned_components"
    package.mkdir(parents=True)
    descriptor = tmp_path / "components.pymodule"
    descriptor.write_text(
        "name: components\nroot: Scripts\npackages: [owned_components]\n",
        encoding="utf-8",
    )

    def write_component(version: int) -> None:
        (package / "__init__.py").write_text(
            "from termin.scene import PythonComponent\n"
            "class OwnedLifecycleComponent(PythonComponent):\n"
            f"    version = {version}\n",
            encoding="utf-8",
        )

    registry = ComponentRegistry.instance()
    registry.unregister_python("OwnedLifecycleComponent")
    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    try:
        write_component(1)
        assert runtime.load_project(tmp_path)
        first_class = sys.modules["owned_components"].OwnedLifecycleComponent
        assert registry.has("OwnedLifecycleComponent")
        assert first_class.version == 1

        write_component(2)
        assert runtime.reload_module("components")
        second_class = sys.modules["owned_components"].OwnedLifecycleComponent
        assert registry.has("OwnedLifecycleComponent")
        assert second_class is not first_class
        assert second_class.version == 2

        assert runtime.unload_module("components")
        assert not registry.has("OwnedLifecycleComponent")
        assert "owned_components" not in sys.modules
    finally:
        runtime.close()
        registry.unregister_python("OwnedLifecycleComponent")
        termin.bootstrap.shutdown_player()


def test_pymodule_world_controller_uses_commit_reload_and_unload_protocol(
    tmp_path: Path,
) -> None:
    from termin.engine._engine_native import _world_controller_type_info

    source_root = tmp_path / "Scripts"
    package = source_root / "owned_application"
    package.mkdir(parents=True)
    descriptor = tmp_path / "application.pymodule"
    descriptor.write_text(
        "name: application\nroot: Scripts\npackages: [owned_application]\n",
        encoding="utf-8",
    )

    def write_application(version: int) -> None:
        (package / "__init__.py").write_text(
            "from termin.engine import WorldController\n"
            "class OwnedGameDirector(WorldController):\n"
            f"    version = {version}\n"
            "    def start(self, context):\n"
            "        pass\n"
            "    def stop(self, context):\n"
            "        pass\n",
            encoding="utf-8",
        )

    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    try:
        write_application(1)
        assert runtime.load_project(tmp_path)
        first_class = sys.modules["owned_application"].OwnedGameDirector
        first_info = _world_controller_type_info("OwnedGameDirector")
        assert first_info is not None
        assert first_info["owner"] == "application"
        assert first_info["python_class"] is first_class
        assert first_class.version == 1

        write_application(2)
        assert runtime.reload_module("application")
        second_class = sys.modules["owned_application"].OwnedGameDirector
        second_info = _world_controller_type_info("OwnedGameDirector")
        assert second_info is not None
        assert second_info["python_class"] is second_class
        assert second_class is not first_class
        assert second_class.version == 2

        assert runtime.unload_module("application")
        assert _world_controller_type_info("OwnedGameDirector") is None
        assert "owned_application" not in sys.modules
    finally:
        runtime.close()


def test_failed_pymodule_import_never_publishes_world_controller(
    tmp_path: Path,
) -> None:
    from termin.engine import list_python_world_controller_owner
    from termin.engine._engine_native import _world_controller_type_info

    source_root = tmp_path / "Scripts"
    package = source_root / "broken_application"
    package.mkdir(parents=True)
    (package / "__init__.py").write_text(
        "from termin.engine import WorldController\n"
        "class BrokenGameDirector(WorldController):\n"
        "    def start(self, context):\n"
        "        pass\n"
        "    def stop(self, context):\n"
        "        pass\n"
        "raise RuntimeError('injected application import failure')\n",
        encoding="utf-8",
    )
    (tmp_path / "application.pymodule").write_text(
        "name: broken-application\nroot: Scripts\npackages: [broken_application]\n",
        encoding="utf-8",
    )

    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    try:
        assert not runtime.load_project(tmp_path)
        assert "injected application import failure" in runtime.last_error
        assert _world_controller_type_info("BrokenGameDirector") is None
        assert list_python_world_controller_owner("broken-application") == []
        assert "broken_application" not in sys.modules
    finally:
        runtime.close()


def test_pymodule_rejected_descriptor_commit_leaves_no_partial_facets(tmp_path: Path) -> None:
    import termin.bootstrap
    from termin.inspect import InspectRegistry
    from termin.scene import ComponentRegistry, PythonComponent, publish_python_component

    termin.bootstrap.bootstrap_player()

    class ModuleCommitCollisionComponent(PythonComponent):
        pass

    publish_python_component(ModuleCommitCollisionComponent, owner="existing-test-owner")

    source_root = tmp_path / "Scripts"
    package = source_root / "rejected_components"
    package.mkdir(parents=True)
    (tmp_path / "rejected.pymodule").write_text(
        "name: rejected\nroot: Scripts\npackages: [rejected_components]\n",
        encoding="utf-8",
    )
    (package / "__init__.py").write_text(
        "from termin.scene import PythonComponent\n"
        "class PartialCommitProbeComponent(PythonComponent):\n"
        "    pass\n"
        "class ModuleCommitCollisionComponent(PythonComponent):\n"
        "    pass\n",
        encoding="utf-8",
    )

    components = ComponentRegistry.instance()
    inspect = InspectRegistry.instance()
    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    try:
        assert not runtime.load_project(tmp_path)
        assert components.get_class("ModuleCommitCollisionComponent") is ModuleCommitCollisionComponent
        assert not components.has("PartialCommitProbeComponent")
        assert not inspect.has_type("PartialCommitProbeComponent")
        assert "rejected_components" not in sys.modules
    finally:
        runtime.close()
        components.unregister_python("ModuleCommitCollisionComponent")
        termin.bootstrap.shutdown_player()


def test_failed_python_load_does_not_orphan_imports_or_paths(tmp_path: Path) -> None:
    source_root = _write_python_module(
        tmp_path,
        packages=("sample_module", "missing_sample_module"),
    )
    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)

    assert not runtime.load_project(tmp_path)
    assert "sample_module" not in sys.modules
    assert str(source_root.resolve()) in sys.path
    assert runtime.close()
    assert str(source_root.resolve()) not in sys.path


def test_python_session_paths_survive_module_unload_and_reload(tmp_path: Path) -> None:
    first_root = _write_python_module(tmp_path)
    second_root = tmp_path / "SecondScripts"
    second_package = second_root / "second_module"
    second_package.mkdir(parents=True)
    (second_package / "__init__.py").write_text("VALUE = 84\n", encoding="utf-8")
    (tmp_path / "second.pymodule").write_text(
        "name: second\nroot: SecondScripts\npackages: [second_module]\n",
        encoding="utf-8",
    )

    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    assert runtime.load_project(tmp_path)

    first_path = str(first_root.resolve())
    second_path = str(second_root.resolve())
    assert sys.path.count(first_path) == 1
    assert sys.path.count(second_path) == 1

    assert runtime.unload_module("sample")
    assert first_path in sys.path
    assert second_path in sys.path
    assert runtime.load_module("sample")
    assert runtime.reload_module("sample")
    assert sys.path.count(first_path) == 1
    assert sys.path.count(second_path) == 1

    assert runtime.close()
    assert first_path not in sys.path
    assert second_path not in sys.path


def test_python_session_does_not_claim_preexisting_equal_path(tmp_path: Path) -> None:
    source_root = _write_python_module(tmp_path)
    source_path = str(source_root.resolve())
    sys.path.insert(0, source_path)
    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    try:
        assert runtime.load_project(tmp_path)
        assert sys.path.count(source_path) == 1
        assert runtime.close()
        assert sys.path.count(source_path) == 1
    finally:
        if not runtime.closed:
            runtime.close()
        sys.path.remove(source_path)
        sys.modules.pop("sample_module", None)


def test_repeated_project_runtimes_own_independent_path_lifecycles(tmp_path: Path) -> None:
    source_root = _write_python_module(tmp_path)
    source_path = str(source_root.resolve())

    for _ in range(2):
        runtime = ProjectModulesRuntime()
        runtime.set_sync_live_scenes(False)
        assert runtime.load_project(tmp_path)
        assert sys.path.count(source_path) == 1
        assert runtime.close()
        assert source_path not in sys.path
        assert "sample_module" not in sys.modules

    venv_python = tmp_path / ".venv" / (
        "Scripts/python.exe" if sys.platform == "win32" else "bin/python"
    )
    assert venv_python.is_file()


def test_python_environment_setup_failure_prevents_import_and_leaves_no_paths(
    tmp_path: Path,
) -> None:
    source_root = _write_python_module(tmp_path)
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

    assert not runtime.discover(tmp_path)
    assert "Project venv is incomplete" in runtime.last_error
    assert str(source_root.resolve()) not in sys.path
    assert "sample_module" not in sys.modules
    assert runtime.shutdown()


def test_preimported_package_survives_failed_load_and_unload(tmp_path: Path) -> None:
    source_root = _write_python_module(
        tmp_path,
        packages=("sample_module", "missing_sample_module"),
    )
    source_path = str(source_root.resolve())
    sys.path.insert(0, source_path)
    __import__("sample_module")
    original = sys.modules["sample_module"]
    try:
        failed_runtime = _runtime_without_project_venv()
        failed_runtime.set_sync_live_scenes(False)
        assert not failed_runtime.load_project(tmp_path)
        assert sys.modules["sample_module"] is original
        assert failed_runtime.close()
        assert sys.modules["sample_module"] is original

        (tmp_path / "sample.pymodule").write_text(
            "name: sample\nroot: Scripts\npackages: [sample_module]\n",
            encoding="utf-8",
        )
        runtime = _runtime_without_project_venv()
        runtime.set_sync_live_scenes(False)
        assert runtime.load_project(tmp_path)
        assert runtime.unload_module("sample")
        assert sys.modules["sample_module"] is original
        assert runtime.close()
        assert sys.modules["sample_module"] is original
    finally:
        sys.modules.pop("sample_module", None)
        sys.path.remove(source_path)


def test_overlapping_python_package_claims_fail_before_import(tmp_path: Path) -> None:
    source_root = tmp_path / "Scripts"
    package = source_root / "shared_package"
    child = package / "child"
    child.mkdir(parents=True)
    (package / "__init__.py").write_text("VALUE = 1\n", encoding="utf-8")
    (child / "__init__.py").write_text("VALUE = 2\n", encoding="utf-8")
    (tmp_path / "first.pymodule").write_text(
        "name: first\nroot: Scripts\npackages: [shared_package]\n",
        encoding="utf-8",
    )
    (tmp_path / "second.pymodule").write_text(
        "name: second\nroot: Scripts\npackages: [shared_package.child]\n",
        encoding="utf-8",
    )

    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    assert not runtime.load_project(tmp_path)
    assert "Python package namespace overlap" in runtime.last_error
    assert "first" in runtime.last_error
    assert "second" in runtime.last_error
    assert "shared_package" not in sys.modules
    assert str(source_root.resolve()) not in sys.path
    assert runtime.close()


@pytest.mark.parametrize("failure", [None, "import", "commit"])
def test_python_frame_passes_follow_project_owner_transactions(tmp_path, monkeypatch, failure) -> None:
    from termin import render_framework
    from termin.inspect import _inspect_native
    from termin.render_framework import python_pass

    owner = "sample"
    first = "OwnedLifecycleAPass"
    second = "OwnedLifecycleBPass"
    source_root = _write_python_module(tmp_path)
    source = source_root / "sample_module" / "__init__.py"
    python_pass.register_loaded_python_passes()

    def write_passes(version: int) -> None:
        source.write_text(
            "from termin.render_framework import PythonFramePass, tc_pass_registry_has\n"
            f"class {first}(PythonFramePass):\n"
            f"    version = {version!r}\n"
            f"assert not tc_pass_registry_has({first!r})\n"
            f"class {second}({first}):\n"
            "    pass\n"
            f"assert not tc_pass_registry_has({second!r})\n"
            + ("raise RuntimeError('injected pass import failure')\n" if failure == "import" else ""),
            encoding="utf-8",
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
    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    try:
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
            assert "sample_module" in sys.modules
            assert render_framework.tc_pass_registry_has(first)

        assert runtime.unload_module(owner)
        assert_removed()
    finally:
        runtime.close()


def test_partial_python_import_evicts_only_transaction_modules(tmp_path: Path) -> None:
    source_root = tmp_path / "Scripts"
    package = source_root / "broken_package"
    package.mkdir(parents=True)
    (package / "child.py").write_text("VALUE = 42\n", encoding="utf-8")
    (package / "__init__.py").write_text(
        "from . import child\nraise RuntimeError('injected partial import failure')\n",
        encoding="utf-8",
    )
    (tmp_path / "broken.pymodule").write_text(
        "name: broken\nroot: Scripts\npackages: [broken_package]\n",
        encoding="utf-8",
    )

    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    assert not runtime.load_project(tmp_path)
    assert "injected partial import failure" in runtime.last_error
    assert "broken_package" not in sys.modules
    assert "broken_package.child" not in sys.modules
    assert runtime.close()


def test_unload_preserves_replaced_sys_modules_mapping(tmp_path: Path) -> None:
    _write_python_module(tmp_path)
    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    assert runtime.load_project(tmp_path)
    original = sys.modules["sample_module"]
    replacement = types.ModuleType("sample_module")
    sys.modules["sample_module"] = replacement

    assert runtime.unload_module("sample")
    assert sys.modules["sample_module"] is replacement
    assert original is not replacement
    assert runtime.close()
    assert sys.modules["sample_module"] is replacement
    sys.modules.pop("sample_module", None)


def test_python_reload_publishes_new_namespace_and_keeps_old_references(
    tmp_path: Path,
) -> None:
    source_root = _write_python_module(tmp_path)
    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    assert runtime.load_project(tmp_path)
    old_module = sys.modules["sample_module"]
    assert old_module.VALUE == 42

    (source_root / "sample_module" / "__init__.py").write_text(
        "VALUE = 840\n",
        encoding="utf-8",
    )
    assert runtime.reload_module("sample")
    new_module = sys.modules["sample_module"]
    assert new_module is not old_module
    assert new_module.VALUE == 840
    assert old_module.VALUE == 42
    assert runtime.close()
    assert "sample_module" not in sys.modules


def test_loading_new_descriptor_rebuilds_runtime_without_orphaning_handles(
    tmp_path: Path,
) -> None:
    _write_python_module(tmp_path)
    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    assert runtime.load_project(tmp_path)

    second_package = tmp_path / "Scripts" / "second_module"
    second_package.mkdir()
    (second_package / "__init__.py").write_text("VALUE = 84\n", encoding="utf-8")
    second_descriptor = tmp_path / "second.pymodule"
    second_descriptor.write_text(
        "name: second\nroot: Scripts\npackages: [second_module]\n",
        encoding="utf-8",
    )

    assert runtime.load_descriptor(second_descriptor)
    assert runtime.find("sample") is not None
    assert runtime.find("second") is not None
    assert "sample_module" in sys.modules
    assert "second_module" in sys.modules

    assert runtime.close()
    assert "sample_module" not in sys.modules
    assert "second_module" not in sys.modules


def test_invalid_descriptor_reload_keeps_module_loaded_and_dirty(tmp_path: Path) -> None:
    _write_python_module(tmp_path)
    descriptor = tmp_path / "sample.pymodule"
    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    assert runtime.load_project(tmp_path)

    assert runtime.mark_modules_dirty_for_path(descriptor) == ["sample"]
    descriptor.write_text("name: sample\npackages: [\n", encoding="utf-8")

    assert not runtime.reload_dirty_modules()
    assert "sample" in runtime.dirty_modules()
    assert "sample_module" in sys.modules
    assert str(descriptor) in runtime.last_error

    descriptor.write_text(
        "name: sample\nroot: Scripts\npackages: [sample_module]\n",
        encoding="utf-8",
    )
    assert runtime.close()
    assert "sample_module" not in sys.modules


def test_module_registration_commit_failure_is_propagated_and_retryable() -> None:
    module_id = "registration_commit_failure_probe"
    package = "registration_commit_failure_probe_package"
    module_context.register_module_packages(module_id, [package])

    original_cleanup = module_context._unregister_python_component_classes

    def fail_cleanup(owner: str) -> None:
        assert owner == module_id
        raise RuntimeError("injected registration cleanup failure")

    module_context._unregister_python_component_classes = fail_cleanup
    try:
        with pytest.raises(RuntimeError, match="injected registration cleanup failure"):
            module_context.unregister_module_owner(module_id)
        assert module_context.owner_for_python_module(package) == module_id
    finally:
        module_context._unregister_python_component_classes = original_cleanup

    module_context.unregister_module_owner(module_id)
    assert module_context.owner_for_python_module(package) is None


def test_owner_contribution_cleanup_resumes_at_each_failed_participant() -> None:
    module_id = "owner_participant_retry_probe"
    identities = ["synthetic-first", "synthetic-second", "synthetic-third"]
    calls = {identity: 0 for identity in identities}
    failing: str | None = None

    def participant(identity: str):
        def revoke(owner: str) -> list[str]:
            nonlocal failing
            assert owner == module_id
            calls[identity] += 1
            if failing == identity:
                failing = None
                raise RuntimeError(f"injected {identity} failure")
            return [f"{identity}-contribution"]

        return module_context.OwnerContributionParticipant(
            identity,
            revoke,
            lambda owner: (),
        )

    for identity in identities:
        module_context.register_owner_contribution_participant(participant(identity))

    try:
        for failed_index, identity in enumerate(identities):
            module_context.register_module_packages(module_id, [f"{module_id}_{identity}"])
            calls.update({candidate: 0 for candidate in identities})
            failing = identity
            with pytest.raises(RuntimeError, match=f"injected {identity} failure"):
                module_context.unregister_module_owner(module_id)

            completed_before_failure = identities[:failed_index]
            assert all(calls[candidate] == 1 for candidate in completed_before_failure)
            module_context.unregister_module_owner(module_id)
            assert all(calls[candidate] == 1 for candidate in completed_before_failure)
            assert all(calls[candidate] >= 1 for candidate in identities[failed_index:])
    finally:
        for identity in identities:
            module_context.unregister_owner_contribution_participant(identity)
        module_context.unregister_module_packages(module_id)


def test_owner_contribution_commits_are_ordered_and_cleanup_partial_failure() -> None:
    module_id = "owner_commit_participant_probe"
    events: list[str] = []

    def participant(
        identity: str,
        *,
        fail_commit: bool = False,
        cleanup_order: int = 0,
    ):
        def commit(owner: str) -> list[str]:
            assert owner == module_id
            events.append(f"commit:{identity}")
            if fail_commit:
                raise RuntimeError(f"injected {identity} commit failure")
            return [f"{identity}-contribution"]

        def revoke(owner: str) -> list[str]:
            assert owner == module_id
            events.append(f"revoke:{identity}")
            return [f"{identity}-contribution"]

        return module_context.OwnerContributionParticipant(
            identity,
            revoke,
            lambda owner: (),
            commit,
            cleanup_order,
        )

    identities = ["synthetic-commit-first", "synthetic-commit-second"]
    module_context.register_owner_contribution_participant(
        participant(identities[0], cleanup_order=20)
    )
    module_context.register_owner_contribution_participant(
        participant(identities[1], fail_commit=True, cleanup_order=10)
    )
    module_context.register_module_packages(module_id, [module_id])
    try:
        with pytest.raises(RuntimeError, match="injected synthetic-commit-second"):
            module_context.publish_module_owner(module_id)
        assert events[:2] == [
            "commit:synthetic-commit-first",
            "commit:synthetic-commit-second",
        ]

        module_context.unregister_module_owner(module_id)
        assert events[2:] == [
            "revoke:synthetic-commit-second",
            "revoke:synthetic-commit-first",
        ]
    finally:
        for identity in identities:
            module_context.unregister_owner_contribution_participant(identity)
        module_context.unregister_module_packages(module_id)


def test_each_builtin_owner_participant_failure_is_retryable(monkeypatch) -> None:
    module_id = "builtin_owner_participant_retry_probe"
    revoke_functions = [
        "_unregister_python_component_classes",
        "_unregister_python_frame_pass_classes",
        "_unregister_python_kinds",
        "_commit_runtime_type_records",
        "_revoke_module_packages",
    ]

    for function_name in revoke_functions:
        original = module_context.__dict__[function_name]
        failure_calls = 0

        def fail_once(owner: str, *, name: str = function_name) -> list[str]:
            nonlocal failure_calls
            assert owner == module_id
            failure_calls += 1
            raise RuntimeError(f"injected {name} failure")

        module_context.register_module_packages(
            module_id, [f"{module_id}_{function_name}"]
        )
        monkeypatch.setattr(module_context, function_name, fail_once)
        with pytest.raises(RuntimeError, match=f"injected {function_name} failure"):
            module_context.unregister_module_owner(module_id)
        assert failure_calls == 1

        monkeypatch.setattr(module_context, function_name, original)
        module_context.unregister_module_owner(module_id)
        assert module_context.owner_for_python_module(
            f"{module_id}_{function_name}"
        ) is None


def test_owner_contribution_audit_rejects_synthetic_leak_and_preserves_foreign_owner() -> None:
    module_id = "owner_audit_probe"
    foreign_owner = "owner_audit_foreign"
    remaining = {module_id: {"leaked"}, foreign_owner: {"foreign"}}
    revoke_calls = 0

    def revoke(owner: str) -> list[str]:
        nonlocal revoke_calls
        revoke_calls += 1
        return []

    participant = module_context.OwnerContributionParticipant(
        "synthetic-leak-audit",
        revoke,
        lambda owner: sorted(remaining.get(owner, ())),
    )
    module_context.register_owner_contribution_participant(participant)
    module_context.register_module_packages(module_id, [module_id])
    try:
        with pytest.raises(RuntimeError, match="synthetic-leak-audit"):
            module_context.unregister_module_owner(module_id)
        assert remaining[foreign_owner] == {"foreign"}

        remaining[module_id].clear()
        module_context.unregister_module_owner(module_id)
        assert revoke_calls == 2
        assert remaining[foreign_owner] == {"foreign"}

        module_context.unregister_module_owner(module_id)
        assert revoke_calls == 2
    finally:
        module_context.unregister_owner_contribution_participant(
            "synthetic-leak-audit"
        )
        module_context.unregister_module_packages(module_id)


def test_package_owner_claims_are_explicit_and_cannot_be_overwritten() -> None:
    module_context.register_module_packages("outer", ["gameplay"])
    module_context.register_module_packages("inner", ["gameplay.tools"])
    try:
        assert module_context.owner_for_python_module("gameplay.player") == "outer"
        assert module_context.owner_for_python_module("gameplay.tools.editor") == "inner"
        with pytest.raises(RuntimeError, match="already owned by module 'outer'"):
            module_context.register_module_packages("intruder", ["gameplay"])
        assert module_context.owner_for_python_module("gameplay.player") == "outer"
    finally:
        module_context.unregister_module_packages("inner")
        module_context.unregister_module_packages("outer")


def test_python_backend_commit_failure_enters_retryable_cleanup_state(
    tmp_path: Path,
) -> None:
    _write_python_module(tmp_path)
    runtime = _runtime_without_project_venv()
    runtime.set_sync_live_scenes(False)
    assert runtime.load_project(tmp_path)

    original_cleanup = module_context._unregister_python_component_classes

    def fail_cleanup(owner: str) -> None:
        assert owner == "sample"
        raise RuntimeError("injected backend registration commit failure")

    module_context._unregister_python_component_classes = fail_cleanup
    try:
        assert not runtime.unload_module("sample")
        assert "injected backend registration commit failure" in runtime.last_error
        assert "sample_module" in sys.modules
        record = runtime.find("sample")
        assert record is not None
        assert record.state.name == "CleanupFailed"
        assert record.cleanup_phase.name == "BackendUnload"
    finally:
        module_context._unregister_python_component_classes = original_cleanup

    assert runtime.unload_module("sample")
    assert "sample_module" not in sys.modules
    assert runtime.close()


def test_artifact_preparation_runs_isolated_from_live_runtime(tmp_path: Path) -> None:
    (tmp_path / "Game.terminproj").write_text("{}", encoding="utf-8")
    _write_python_module(tmp_path)
    runtime = ProjectModulesRuntime()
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
    assert runtime.close()

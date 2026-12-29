import json
import sys
from pathlib import Path
from unittest.mock import Mock

import pytest

from termin.default_assets.resource_manager import DefaultResourceManager
from termin.editor_core.file_processors import (
    ComponentFileProcessor,
    ModuleFileProcessor,
    ModuleInputFileProcessor,
)
from termin.editor_core.project_file_watcher import ProjectFileWatcher, create_editor_project_file_watcher
from termin.project.settings import ProjectSettingsManager
from termin.project_modules import runtime as modules
from termin_assets import project_file_watcher as watcher_module
from termin_assets import read_spec_file
from termin_assets.plugin_preloader import PluginPreLoader


@pytest.fixture
def settings(monkeypatch):
    manager = ProjectSettingsManager()
    monkeypatch.setattr(ProjectSettingsManager, "_instance", manager)
    return manager.settings


@pytest.fixture(autouse=True)
def synchronous_watching(monkeypatch, settings):
    # Deliver events explicitly. The assets suite checks the debounce clock.
    monkeypatch.setattr(ProjectFileWatcher, "_start_observer", lambda self, path: None)
    monkeypatch.setattr(watcher_module, "DEBOUNCE_DELAY_S", 0)


@pytest.fixture
def manager():
    resources = DefaultResourceManager()
    yield resources
    resources.clear_runtime_state()


@pytest.fixture
def reloaded():
    return Mock()


@pytest.fixture
def watcher(manager, reloaded):
    watcher, _ = create_editor_project_file_watcher(manager, on_resource_reloaded=reloaded)
    return watcher


@pytest.fixture
def runtime(monkeypatch):
    with modules.ProjectModulesRuntime(use_project_venv=False) as runtime:
        monkeypatch.setattr(
            runtime, "mark_modules_dirty_for_path", Mock(wraps=runtime.mark_modules_dirty_for_path),
        )
        monkeypatch.setattr(runtime, "reload_descriptor", Mock(wraps=runtime.reload_descriptor))
        monkeypatch.setattr(runtime, "reload_modules_for_path", Mock(wraps=runtime.reload_modules_for_path))
        monkeypatch.setattr(modules, "get_project_modules_runtime", lambda: runtime)
        yield runtime


def _event(watcher, path: Path, kind: str) -> None:
    watcher._enqueue_change(str(path), kind)
    watcher.poll()


@pytest.mark.parametrize(("relative", "processor_type", "owner"), [
    ("gameplay.pymodule", ModuleFileProcessor, "gameplay"),
    ("gameplay/components.py", ComponentFileProcessor, "gameplay"),
    ("native/core.module", ModuleInputFileProcessor, "core"),
    ("native/src/core.cpp", ModuleInputFileProcessor, "core"),
])
def test_module_scan_is_inert_and_live_changes_only_mark_owner_dirty(
    tmp_path, watcher, runtime, reloaded, relative, processor_type, owner,
):
    (tmp_path / "gameplay.pymodule").write_text(
        "name: gameplay\nroot: .\npackages: [gameplay]\n", encoding="utf-8",
    )
    (tmp_path / "gameplay").mkdir()
    (tmp_path / "gameplay/components.py").touch()
    (tmp_path / "native/src").mkdir(parents=True)
    (tmp_path / "native/core.module").write_text(
        '{"name": "core", "build": {"output": "core.so"}}', encoding="utf-8",
    )
    (tmp_path / "native/src/core.cpp").touch()
    assert runtime.discover_project(tmp_path), runtime.last_error
    watcher.watch_directory(str(tmp_path))

    path = tmp_path / relative
    processor = watcher.get_processor(path.suffix)
    assert isinstance(processor, processor_type)
    assert str(path) in watcher.watched_files
    assert processor.get_tracked_files()[str(path)] == set()
    assert watcher.get_stats()[processor.resource_type] == processor.get_file_count()
    runtime.mark_modules_dirty_for_path.assert_not_called()

    def expect_change(kind):
        runtime.clear_dirty_module(owner)
        runtime.mark_modules_dirty_for_path.reset_mock()
        _event(watcher, path, kind)
        runtime.mark_modules_dirty_for_path.assert_called_once()
        dirty = runtime.dirty_modules()
        assert list(dirty) == [owner], kind
        assert str(path) in dirty[owner][0], kind

    contents = path.read_bytes()
    expect_change("modified")
    assert processor.get_tracked_files()[str(path)] == {owner}
    path.unlink()
    expect_change("deleted")
    assert str(path) not in watcher.watched_files
    assert str(path) not in processor.get_tracked_files()
    path.write_bytes(contents)
    expect_change("created")
    assert str(path) in watcher.watched_files
    assert processor.get_tracked_files()[str(path)] == {owner}
    runtime.reload_descriptor.assert_not_called()
    runtime.reload_modules_for_path.assert_not_called()
    reloaded.assert_not_called()


def test_created_native_sources_exclude_build_outputs(tmp_path, watcher, runtime):
    (tmp_path / "core.module").write_text(
        '{"name": "core", "build": {"output": "build/core.so"}}', encoding="utf-8",
    )
    assert runtime.discover_project(tmp_path), runtime.last_error
    watcher.watch_directory(str(tmp_path))

    generated = tmp_path / "build/generated.cpp"
    generated.parent.mkdir()
    generated.touch()
    _event(watcher, generated, "created")
    assert str(generated) in watcher.watched_files
    assert runtime.dirty_modules() == {}

    source = tmp_path / "core.cpp"
    source.touch()
    _event(watcher, source, "created")
    assert str(source) in watcher.watched_files
    assert list(runtime.dirty_modules()) == ["core"]


def test_project_modules_runtime_reload_dirty_modules_coalesces_loaded_dependents(tmp_path, monkeypatch):
    for name, dependency in (("watch_core", ""), ("watch_leaf", "watch_core")):
        (tmp_path / f"{name}.pymodule").write_text(
            f"name: {name}\nroot: .\npackages: [{name}]\ndependencies: [{dependency}]\n",
            encoding="utf-8",
        )
        (tmp_path / name).mkdir()
        (tmp_path / name / "__init__.py").touch()

    with modules.ProjectModulesRuntime(use_project_venv=False) as runtime:
        assert runtime.load_project(tmp_path), runtime.last_error
        before = {name: sys.modules[name] for name in ("watch_core", "watch_leaf")}
        for name in before:
            source = tmp_path / name / "__init__.py"
            assert runtime.module_ids_for_path(source) == [name]
            assert runtime.mark_modules_dirty_for_path(source) == [name]

        reload_module = Mock(wraps=runtime.reload_module)
        monkeypatch.setattr(runtime, "reload_module", reload_module)
        assert runtime.reload_dirty_modules(), runtime.last_error

        reload_module.assert_called_once_with("watch_core")
        assert runtime.dirty_modules() == {}
        for name, old_module in before.items():
            assert sys.modules[name] is not old_module


def test_standalone_python_stays_inert_until_module_discovery(tmp_path, watcher, runtime):
    marker = tmp_path / "executed.txt"
    script = tmp_path / "service.py"
    script.write_text(
        f"from pathlib import Path\nPath({str(marker)!r}).write_text('executed')\n",
        encoding="utf-8",
    )
    watcher.watch_directory(str(tmp_path))
    processor = watcher.get_processor(".py")
    assert watcher.watched_files == {str(script)}
    assert processor.get_tracked_files() == {str(script): set()}
    runtime.mark_modules_dirty_for_path.assert_not_called()

    added = tmp_path / "new.py"
    added.write_bytes(script.read_bytes())
    _event(watcher, added, "created")
    _event(watcher, added, "modified")

    assert [Path(call.args[0]) for call in runtime.mark_modules_dirty_for_path.call_args_list] == [added, added]
    assert processor.get_tracked_files() == {str(script): set()}

    descriptor = tmp_path / "gameplay.pymodule"
    descriptor.write_text("name: gameplay\nroot: .\npackages: [new]\n", encoding="utf-8")
    _event(watcher, descriptor, "created")
    assert watcher.get_processor(".pymodule").get_tracked_files() == {str(descriptor): set()}
    assert runtime.dirty_modules() == {}

    assert runtime.discover_project(tmp_path), runtime.last_error
    _event(watcher, added, "modified")
    assert processor.get_tracked_files()[str(added)] == {"gameplay"}
    assert not marker.exists()


def test_scan_and_live_events_respect_service_and_project_exclusions(tmp_path, settings, watcher, runtime):
    settings.ignored_resource_paths = ["Ignored", "Loose.png", "tests"]
    ignored = [
        tmp_path / ".termin/shader-artifacts/shaders/opengl/compiled.shader",
        tmp_path / ".venv/site-packages/dependency.py",
        tmp_path / "tests/test_component.py",
        tmp_path / "Ignored/Skip.png",
        tmp_path / "Loose.png",
        tmp_path / "Loose.png.meta",
    ]
    script = tmp_path / "Scripts/gameplay.py"
    for path in [*ignored, script]:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.touch()
    watcher.watch_directory(str(tmp_path))

    assert watcher.watched_files == {str(script)}
    for path in ignored:
        assert watcher.get_processor(path.suffix) or path.suffix == ".meta"
        for kind in ("created", "modified"):
            watcher._enqueue_change(str(path), kind)
            assert not watcher.has_pending, (path, kind)

    _event(watcher, script, "modified")
    runtime.mark_modules_dirty_for_path.assert_called_once_with(str(script))


def test_project_file_watcher_registers_stdlib_pipeline_and_reports_user_collision(
    tmp_path: Path, monkeypatch, manager,
) -> None:
    from termin.default_assets.render.pipeline_plugin import PipelineImportPlugin
    from termin.stdlib import sync_stdlib

    sync_stdlib(tmp_path)
    source = tmp_path / "stdlib/pipelines/DeferredPrototype.pipeline"
    sources = set(source.parent.glob("*.pipeline"))
    assert {
        source, source.with_name("HomogeneousFog.pipeline"), source.with_name("Atmosphere.pipeline"),
        source.with_name("SunlitAtmosphere.pipeline"),
    } <= sources
    expected = {str(path): {read_spec_file(str(path))["uuid"]} for path in sources}

    errors = []
    monkeypatch.setattr(watcher_module.log, "error", errors.append)

    watcher = ProjectFileWatcher()
    preloader = PluginPreLoader(PipelineImportPlugin(), manager)
    watcher.register_processor(preloader)
    manager.register_builtin_pipelines()
    assert manager.get_pipeline_asset("DeferredPrototype") is None
    watcher.watch_directory(str(tmp_path))

    for path in sources:
        asset = manager.get_pipeline_asset(path.stem)
        assert asset is not None
        assert asset.source_path == path
        assert {asset.uuid} == expected[str(path)]
        assert str(path.with_suffix(".pipeline.meta")) in watcher.watched_files
    pipeline = manager.get_pipeline_asset("DeferredPrototype")
    assert preloader.get_tracked_files() == expected
    assert not errors

    collision = tmp_path / "Assets/DeferredPrototype.pipeline"
    collision.parent.mkdir()
    collision.write_bytes(source.read_bytes())
    watcher.rescan()

    collisions = [message for message in errors if "UUID collision" in message]
    assert len(collisions) == 1
    assert str(collision) in collisions[0]
    assert preloader.get_tracked_files() == expected
    assert manager.get_pipeline_asset("DeferredPrototype") is pipeline


@pytest.fixture
def textures(watcher, manager, monkeypatch):
    monkeypatch.setattr(manager, "register_file", Mock(wraps=manager.register_file))
    monkeypatch.setattr(manager, "reload_file_status", Mock(wraps=manager.reload_file_status))
    return watcher.get_processor(".png")


def _texture(path: Path, uuid: str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.touch()  # Registration is lazy and does not decode pixels.
    meta = path.with_suffix(".png.meta")
    meta.write_text(json.dumps({"uuid": uuid}), encoding="utf-8")
    return meta


def test_scan_preserves_or_generates_identity_and_rescan_drops_only_new_exclusions(
    tmp_path, settings, watcher, manager, textures,
):
    keep = tmp_path / "Textures/Stable.png"
    keep_meta = _texture(keep, "stable-uuid")
    generated = tmp_path / "Generated/Imported.png"
    generated.parent.mkdir()
    generated.touch()
    watcher.watch_directory(str(tmp_path))

    imported = manager.get_texture_asset("Imported")
    assert imported.uuid
    assert read_spec_file(str(generated)) == {"uuid": imported.uuid}
    stable = manager.get_texture_asset("Stable")
    assert stable.uuid == "stable-uuid"
    assert textures.get_tracked_files() == {str(keep): {stable.uuid}, str(generated): {imported.uuid}}
    assert watcher.watched_files == {
        str(keep), str(keep_meta), str(generated), str(generated.with_suffix(".png.meta")),
    }

    settings.ignored_resource_paths = ["Generated"]
    watcher.rescan()

    assert watcher.watched_files == {str(keep), str(keep_meta)}
    assert textures.get_tracked_files() == {str(keep): {stable.uuid}}
    assert manager.get_texture_asset("Stable") is stable
    assert manager.get_texture_asset_by_uuid(imported.uuid) is None
    assert manager.register_file.call_count == 2
    manager.reload_file_status.assert_not_called()


def test_create_modify_burst_registers_once_then_atomic_replace_reloads(
    tmp_path, watcher, manager, textures,
):
    watcher.watch_directory(str(tmp_path))
    path = tmp_path / "Albedo.png"
    meta = _texture(path, "albedo-uuid")
    for item in (meta, path):
        watcher._enqueue_change(str(item), "created")
        watcher._enqueue_change(str(item), "modified")
    watcher.poll()

    assert textures.get_tracked_files() == {str(path): {"albedo-uuid"}}
    assert watcher.watched_files == {str(path), str(meta)}
    manager.register_file.assert_called_once()
    manager.reload_file_status.assert_not_called()

    replacement = tmp_path / "replacement.tmp"
    replacement.write_bytes(b"replacement")
    replacement.replace(path)
    _event(watcher, path, "created")

    manager.register_file.assert_called_once()
    manager.reload_file_status.assert_called_once()
    assert manager.reload_file_status.call_args.args[0].uuid == "albedo-uuid"


def test_project_file_watcher_retries_registration_when_invalid_sidecar_is_fixed(
    tmp_path, watcher, manager, textures, monkeypatch,
):
    watcher.watch_directory(str(tmp_path))
    path = tmp_path / "Albedo.png"
    path.touch()
    meta = path.with_suffix(".png.meta")
    meta.write_text("[]", encoding="utf-8")
    messages = []
    monkeypatch.setattr(watcher_module.log, "info", messages.append)
    _event(watcher, path, "created")

    manager.register_file.assert_not_called()
    assert textures.get_tracked_files() == {}
    assert any("[AssetLoad] end operation=add type=texture status=failed" in msg for msg in messages)

    meta.write_text('{"uuid": "recovered-uuid"}', encoding="utf-8")
    _event(watcher, meta, "modified")

    assert manager.get_texture_asset("Albedo").uuid == "recovered-uuid"
    assert textures.get_tracked_files() == {str(path): {"recovered-uuid"}}
    assert any("[AssetLoad] end operation=meta-reload type=texture status=ok" in msg for msg in messages)


def test_changes_reload_the_resource_and_deletion_clears_tracking(
    tmp_path, watcher, manager, textures, monkeypatch,
):
    path = tmp_path / "Albedo.png"
    meta = _texture(path, "albedo-uuid")
    watcher.watch_directory(str(tmp_path))
    messages = []
    monkeypatch.setattr(watcher_module.log, "info", messages.append)

    asset = manager.get_texture_asset_by_uuid("albedo-uuid")
    for changed, operation, filtering in ((path, "reload", "nearest"), (meta, "meta-reload", "linear")):
        meta.write_text(json.dumps({"uuid": "albedo-uuid", "filter": filtering}), encoding="utf-8")
        _event(watcher, changed, "modified")
        manager.register_file.assert_called_once()
        manager.reload_file_status.assert_called_once()
        assert asset.filter == filtering
        assert asset.source_path == path
        begin, end = [msg for msg in messages if f"operation={operation} " in msg]
        assert begin.startswith("[AssetLoad] begin")
        assert end.startswith("[AssetLoad] end") and "status=ok" in end
        manager.reload_file_status.reset_mock()

    path.unlink()
    _event(watcher, path, "deleted")
    assert str(path) not in watcher.watched_files
    assert textures.get_tracked_files() == {}
    assert manager.get_texture_asset_by_uuid("albedo-uuid") is None

from pathlib import Path
from types import SimpleNamespace
from typing import Set

from termin.default_assets.render.texture_plugin import TextureImportPlugin
from termin.editor_core.project_file_watcher import ProjectFileWatcher
from termin.editor_core.file_processors import ComponentFileProcessor, ModuleFileProcessor, ModuleInputFileProcessor
from termin.project_modules.runtime import ProjectModulesRuntime
from termin_assets import project_file_watcher as watcher_module
from termin_assets.plugin_preloader import PluginPreLoader
from termin_assets.project_file_watcher import FilePreLoader
from termin.project.settings import ProjectSettings, ProjectSettingsManager
from termin_assets import AssetRegistration, FileReloadStatus, PreLoadResult, read_spec_file
from termin_modules import ModuleKind, ModuleState


class RecordingPreLoader(FilePreLoader):
    def __init__(self) -> None:
        super().__init__(resource_manager=None)
        self.changed: list[str] = []

    @property
    def extensions(self) -> Set[str]:
        return {".shader"}

    @property
    def resource_type(self) -> str:
        return "shader"

    def on_file_changed(self, path: str) -> None:
        self.changed.append(path)


class RecordingGlslPreLoader(RecordingPreLoader):
    @property
    def extensions(self) -> Set[str]:
        return {".glsl"}

    @property
    def resource_type(self) -> str:
        return "glsl"


class RecordingPythonPreLoader(RecordingPreLoader):
    @property
    def extensions(self) -> Set[str]:
        return {".py"}

    @property
    def resource_type(self) -> str:
        return "python"


class RecordingModulesRuntime:
    def __init__(self) -> None:
        self.last_error = ""
        self.reloaded_descriptors: list[Path] = []
        self.reloaded_paths: list[Path] = []
        self.dirty_paths: list[Path] = []

    def reload_descriptor(self, path: Path) -> str | None:
        self.reloaded_descriptors.append(Path(path))
        return "gameplay"

    def reload_modules_for_path(self, path: str) -> list[str]:
        self.reloaded_paths.append(Path(path))
        return ["gameplay"]

    def mark_modules_dirty_for_path(self, path: str) -> list[str]:
        self.dirty_paths.append(Path(path))
        return ["native_core"]


class RuntimeUnderTest(ProjectModulesRuntime):
    def __init__(self, records: list[object]) -> None:
        self._records = records
        self._dirty_module_reasons: dict[str, set[str]] = {}

    def records(self) -> list[object]:
        return list(self._records)

    def mark_inputs_changed(self, module_id: str) -> None:
        pass


class ReloadRuntimeUnderTest(RuntimeUnderTest):
    def __init__(self, records: list[object], stale_modules: list[str] | None = None) -> None:
        super().__init__(records)
        self._closed = False
        self._stale_modules = stale_modules or []
        self.reloaded_modules: list[str] = []
        self.fail_modules: set[str] = set()

    def find(self, module_id: str):
        for record in self._records:
            if record.id == module_id:
                return record
        return None

    def stale_modules(self) -> list[str]:
        return list(self._stale_modules)

    def needs_rebuild(self, module_id: str) -> bool:
        return module_id in self._stale_modules

    def needs_reload(self, module_id: str) -> bool:
        return False

    def reload_module(self, module_id: str) -> bool:
        self.reloaded_modules.append(module_id)
        return module_id not in self.fail_modules


class InertComponentResourceManager:
    """A resource manager without any dynamic Python scanning API."""


class UnownedModulesRuntime(RecordingModulesRuntime):
    def mark_modules_dirty_for_path(self, path: str) -> list[str]:
        self.dirty_paths.append(Path(path))
        return []


def test_project_file_watcher_poll_processes_pending_changes(tmp_path: Path) -> None:
    shader_path = tmp_path / "HotReload.shader"
    shader_path.write_text("@program HotReload\n@language slang\n", encoding="utf-8")

    processor = RecordingPreLoader()
    watcher = ProjectFileWatcher()
    watcher.register_processor(processor)

    with watcher._lock:
        watcher._pending_changes[str(shader_path)] = "modified"

    watcher.poll()

    assert processor.changed == [str(shader_path)]


def test_module_file_processor_marks_pymodule_dirty(tmp_path: Path) -> None:
    descriptor = tmp_path / "gameplay.pymodule"
    descriptor.write_text("name: gameplay\n", encoding="utf-8")
    runtime = RecordingModulesRuntime()
    reloaded: list[tuple[str, str]] = []
    processor = ModuleFileProcessor(
        resource_manager=None,
        on_resource_reloaded=lambda resource_type, name: reloaded.append((resource_type, name)),
        modules_runtime_provider=lambda: runtime,
    )

    processor.on_file_changed(str(descriptor))

    assert runtime.dirty_paths == [descriptor]
    assert runtime.reloaded_descriptors == []
    assert reloaded == []


def test_module_file_processor_leaves_cpp_descriptors_to_policy_neutral_input_tracking() -> None:
    processor = ModuleFileProcessor(resource_manager=None)

    assert ".pymodule" in processor.extensions
    assert ".module" not in processor.extensions


def test_module_file_processor_marks_changes_without_auto_reload_mode(tmp_path: Path) -> None:
    descriptor = tmp_path / "gameplay.pymodule"
    descriptor.write_text("name: gameplay\n", encoding="utf-8")
    runtime = RecordingModulesRuntime()
    processor = ModuleFileProcessor(
        resource_manager=None,
        modules_runtime_provider=lambda: runtime,
    )

    processor.on_file_changed(str(descriptor))

    assert runtime.dirty_paths == [descriptor]
    assert runtime.reloaded_descriptors == []


def test_module_file_processor_initial_scan_does_not_mark_pymodule_dirty(tmp_path: Path) -> None:
    descriptor = tmp_path / "gameplay.pymodule"
    descriptor.write_text("name: gameplay\n", encoding="utf-8")
    runtime = RecordingModulesRuntime()
    processor = ModuleFileProcessor(
        resource_manager=None,
        modules_runtime_provider=lambda: runtime,
    )

    processor.on_initial_file_added(str(descriptor))

    assert runtime.dirty_paths == []
    assert processor.get_tracked_files() == {str(descriptor): set()}


def test_module_input_processor_marks_cpp_descriptor_dirty_without_reload(tmp_path: Path) -> None:
    descriptor = tmp_path / "native_core.module"
    descriptor.write_text("name: native_core\ntype: cpp\n", encoding="utf-8")
    runtime = RecordingModulesRuntime()
    processor = ModuleInputFileProcessor(
        resource_manager=None,
        modules_runtime_provider=lambda: runtime,
    )

    processor.on_file_changed(str(descriptor))

    assert runtime.dirty_paths == [descriptor]
    assert runtime.reloaded_descriptors == []


def test_module_input_processor_marks_cpp_source_dirty_without_reload(tmp_path: Path) -> None:
    source = tmp_path / "native_core.cpp"
    source.write_text('extern "C" void module_init() {}\n', encoding="utf-8")
    runtime = RecordingModulesRuntime()
    processor = ModuleInputFileProcessor(
        resource_manager=None,
        modules_runtime_provider=lambda: runtime,
    )

    processor.on_file_changed(str(source))

    assert runtime.dirty_paths == [source]
    assert runtime.reloaded_descriptors == []


def test_module_input_processor_initial_scan_does_not_mark_existing_sources_dirty(tmp_path: Path) -> None:
    source = tmp_path / "native_core.cpp"
    source.write_text('extern "C" void module_init() {}\n', encoding="utf-8")
    runtime = RecordingModulesRuntime()
    processor = ModuleInputFileProcessor(
        resource_manager=None,
        modules_runtime_provider=lambda: runtime,
    )

    processor.on_initial_file_added(str(source))

    assert runtime.dirty_paths == []
    assert processor.get_tracked_files() == {str(source): set()}


def test_module_input_processor_live_created_source_marks_module_dirty(tmp_path: Path) -> None:
    source = tmp_path / "native_core.cpp"
    source.write_text('extern "C" void module_init() {}\n', encoding="utf-8")
    runtime = RecordingModulesRuntime()
    processor = ModuleInputFileProcessor(
        resource_manager=None,
        modules_runtime_provider=lambda: runtime,
    )

    processor.on_file_added(str(source))

    assert runtime.dirty_paths == [source]


def test_project_file_watcher_initial_scan_uses_initial_add_hook_for_module_inputs(tmp_path: Path) -> None:
    source = tmp_path / "native_core.cpp"
    source.write_text('extern "C" void module_init() {}\n', encoding="utf-8")
    runtime = RecordingModulesRuntime()
    processor = ModuleInputFileProcessor(
        resource_manager=None,
        modules_runtime_provider=lambda: runtime,
    )
    watcher = ProjectFileWatcher()
    watcher.register_processor(processor)
    watcher._project_path = str(tmp_path)

    watcher._scan_directory(str(tmp_path))

    assert runtime.dirty_paths == []
    assert watcher.watched_files == {str(source)}


def test_project_file_watcher_live_created_module_input_marks_module_dirty(tmp_path: Path) -> None:
    source = tmp_path / "native_core.cpp"
    source.write_text('extern "C" void module_init() {}\n', encoding="utf-8")
    runtime = RecordingModulesRuntime()
    processor = ModuleInputFileProcessor(
        resource_manager=None,
        modules_runtime_provider=lambda: runtime,
    )
    watcher = ProjectFileWatcher()
    watcher.register_processor(processor)

    with watcher._lock:
        watcher._pending_changes[str(source)] = "created"

    watcher.poll()

    assert runtime.dirty_paths == [source]
    assert watcher.watched_files == {str(source)}


def test_project_modules_runtime_marks_cpp_module_dirty_for_native_input(tmp_path: Path) -> None:
    descriptor = tmp_path / "native_core.module"
    source = tmp_path / "src" / "native_core.cpp"
    source.parent.mkdir()
    descriptor.write_text("name: native_core\ntype: cpp\n", encoding="utf-8")
    source.write_text('extern "C" void module_init() {}\n', encoding="utf-8")
    runtime = RuntimeUnderTest(
        [
            SimpleNamespace(
                id="native_core",
                kind=ModuleKind.Cpp,
                descriptor_path=str(descriptor),
                native_additional_outputs=[],
            )
        ]
    )

    assert runtime.mark_modules_dirty_for_path(source) == ["native_core"]

    dirty = runtime.dirty_modules()
    assert list(dirty) == ["native_core"]
    assert str(source) in dirty["native_core"][0]


def test_project_modules_runtime_ignores_cpp_build_directory_inputs(tmp_path: Path) -> None:
    descriptor = tmp_path / "native_core.module"
    generated = tmp_path / "build" / "generated.cpp"
    generated.parent.mkdir()
    descriptor.write_text("name: native_core\ntype: cpp\n", encoding="utf-8")
    generated.write_text("// generated\n", encoding="utf-8")
    runtime = RuntimeUnderTest(
        [
            SimpleNamespace(
                id="native_core",
                kind=ModuleKind.Cpp,
                descriptor_path=str(descriptor),
                native_additional_outputs=[],
            )
        ]
    )

    assert runtime.mark_modules_dirty_for_path(generated) == []
    assert runtime.dirty_modules() == {}


def test_project_modules_runtime_marks_python_package_dirty(tmp_path: Path) -> None:
    descriptor = tmp_path / "gameplay.pymodule"
    package_file = tmp_path / "gameplay" / "components.py"
    package_file.parent.mkdir()
    descriptor.write_text("name: gameplay\ntype: python\n", encoding="utf-8")
    package_file.write_text("class Probe: pass\n", encoding="utf-8")
    runtime = RuntimeUnderTest(
        [
            SimpleNamespace(
                id="gameplay",
                kind=ModuleKind.Python,
                descriptor_path=str(descriptor),
                python_root=str(tmp_path),
                python_packages=["gameplay"],
            )
        ]
    )

    assert runtime.module_ids_for_path(package_file) == ["gameplay"]
    assert runtime.mark_modules_dirty_for_path(package_file) == ["gameplay"]
    dirty = runtime.dirty_modules()
    assert list(dirty) == ["gameplay"]
    assert str(package_file) in dirty["gameplay"][0]


def test_project_modules_runtime_reload_dirty_modules_coalesces_loaded_dependents(tmp_path: Path) -> None:
    core_dir = tmp_path / "core"
    leaf_dir = tmp_path / "leaf"
    core_dir.mkdir()
    leaf_dir.mkdir()
    core_descriptor = core_dir / "core.module"
    leaf_descriptor = leaf_dir / "leaf.module"
    core_descriptor.write_text("name: core\ntype: cpp\n", encoding="utf-8")
    leaf_descriptor.write_text("name: leaf\ntype: cpp\ndependencies: [core]\n", encoding="utf-8")
    core_source = core_dir / "core.cpp"
    leaf_source = leaf_dir / "leaf.cpp"
    core_source.write_text("// core\n", encoding="utf-8")
    leaf_source.write_text("// leaf\n", encoding="utf-8")

    runtime = ReloadRuntimeUnderTest(
        [
            SimpleNamespace(
                id="core",
                kind=ModuleKind.Cpp,
                descriptor_path=str(core_descriptor),
                native_additional_outputs=[],
                dependencies=[],
                state=ModuleState.Loaded,
            ),
            SimpleNamespace(
                id="leaf",
                kind=ModuleKind.Cpp,
                descriptor_path=str(leaf_descriptor),
                native_additional_outputs=[],
                dependencies=["core"],
                state=ModuleState.Loaded,
            ),
        ]
    )

    assert runtime.mark_modules_dirty_for_path(core_source) == ["core"]
    assert runtime.mark_modules_dirty_for_path(leaf_source) == ["leaf"]

    assert runtime.reload_dirty_modules()

    assert runtime.reloaded_modules == ["core"]
    assert runtime.dirty_modules() == {}


def test_component_processor_marks_package_python_files_dirty(tmp_path: Path) -> None:
    package = tmp_path / "gameplay"
    package.mkdir()
    (package / "__init__.py").write_text("", encoding="utf-8")
    component = package / "components.py"
    component.write_text("class Probe: pass\n", encoding="utf-8")
    runtime = RecordingModulesRuntime()
    processor = ComponentFileProcessor(
        InertComponentResourceManager(),
        modules_runtime_provider=lambda: runtime,
    )

    processor.on_file_changed(str(component))

    assert runtime.dirty_paths == [component]
    assert runtime.reloaded_paths == []


def test_project_file_watcher_initial_scan_keeps_standalone_python_inert(tmp_path: Path) -> None:
    marker = tmp_path / "executed.txt"
    script_path = tmp_path / "Scripts" / "service.py"
    script_path.parent.mkdir()
    script_path.write_text(
        f"from pathlib import Path\nPath({str(marker)!r}).write_text('executed')\n",
        encoding="utf-8",
    )
    runtime = UnownedModulesRuntime()
    processor = ComponentFileProcessor(
        InertComponentResourceManager(),
        modules_runtime_provider=lambda: runtime,
    )
    watcher = ProjectFileWatcher()
    watcher.register_processor(processor)
    watcher._project_path = str(tmp_path)

    watcher._scan_directory(str(tmp_path))

    assert watcher.watched_files == {str(script_path)}
    assert processor.get_tracked_files() == {str(script_path): set()}
    assert runtime.dirty_paths == []
    assert not marker.exists()


def test_component_processor_keeps_unowned_created_and_changed_python_inert(tmp_path: Path) -> None:
    script_path = tmp_path / "Scripts" / "service.py"
    script_path.parent.mkdir()
    script_path.write_text("raise AssertionError('must remain inert')\n", encoding="utf-8")
    runtime = UnownedModulesRuntime()
    processor = ComponentFileProcessor(
        InertComponentResourceManager(),
        modules_runtime_provider=lambda: runtime,
    )
    watcher = ProjectFileWatcher()
    watcher.register_processor(processor)

    _queue_change(watcher, script_path, "created")
    watcher.poll()
    _queue_change(watcher, script_path, "modified")
    watcher.poll()

    assert runtime.dirty_paths == [script_path, script_path]
    assert processor.get_tracked_files() == {}


def test_project_file_watcher_ignores_service_termin_directory_events(tmp_path: Path) -> None:
    artifact_path = tmp_path / ".termin" / "shader-artifacts" / "shaders" / "opengl" / "compiled.frag.glsl"
    artifact_path.parent.mkdir(parents=True)
    artifact_path.write_text("glsl", encoding="utf-8")
    artifact_path.with_name(artifact_path.name + ".artifact").write_text(
        "artifact_metadata_schema=1\n",
        encoding="utf-8",
    )

    processor = RecordingGlslPreLoader()
    watcher = ProjectFileWatcher()
    watcher.register_processor(processor)
    watcher._project_path = str(tmp_path)

    watcher._scan_directory(str(tmp_path))
    watcher._enqueue_change(str(artifact_path), "modified")
    watcher._enqueue_change(str(artifact_path.with_name(artifact_path.name + ".artifact")), "modified")

    assert watcher.watched_files == set()
    assert processor.changed == []
    with watcher._lock:
        assert watcher._pending_changes == {}


def test_project_file_watcher_ignores_project_venv_for_scan_and_live_events(
    tmp_path: Path,
) -> None:
    venv_script = tmp_path / ".venv" / "site-packages" / "dependency.py"
    venv_script.parent.mkdir(parents=True)
    venv_script.write_text("DEPENDENCY = True\n", encoding="utf-8")
    authored_script = tmp_path / "Scripts" / "gameplay.py"
    authored_script.parent.mkdir()
    authored_script.write_text("GAMEPLAY = 1\n", encoding="utf-8")

    processor = RecordingPythonPreLoader()
    watcher = ProjectFileWatcher()
    watcher.register_processor(processor)
    watcher._project_path = str(tmp_path)

    watcher._scan_directory(str(tmp_path))

    assert watcher.watched_files == {str(authored_script)}
    watcher._enqueue_change(str(venv_script), "created")
    watcher._enqueue_change(str(venv_script), "modified")
    with watcher._lock:
        assert watcher._pending_changes == {}

    watcher._enqueue_change(str(authored_script), "modified")
    with watcher._lock:
        watcher._debounce_deadline = 0
    watcher.poll()

    assert processor.changed == [str(authored_script)]


class RecordingAssetCatalog:
    def __init__(self) -> None:
        self.removed_paths: list[str] = []

    def remove_path(self, path: str) -> None:
        self.removed_paths.append(path)


class RecordingResourceManager:
    def __init__(self) -> None:
        self.external_assets = RecordingAssetCatalog()
        self.registered: list[PreLoadResult] = []
        self.reloaded: list[PreLoadResult] = []
        self.unregistered: list[PreLoadResult] = []

    def register_file(self, result: PreLoadResult) -> AssetRegistration | None:
        self.registered.append(result)
        if result.uuid is None:
            return None
        return AssetRegistration(
            type_id=result.resource_type,
            uuid=result.uuid,
            name=Path(result.path).stem,
        )

    def reload_file_status(self, result: PreLoadResult, registration: AssetRegistration) -> FileReloadStatus:
        self.reloaded.append(result)
        return FileReloadStatus.RELOADED if result.uuid == registration.uuid else FileReloadStatus.FAILED

    def unregister_file(self, result: PreLoadResult, registration: AssetRegistration) -> bool:
        self.unregistered.append(result)
        return result.uuid == registration.uuid


def _queue_change(watcher: ProjectFileWatcher, path: Path, kind: str) -> None:
    with watcher._lock:
        watcher._pending_changes[str(path)] = kind


def _set_project_settings(monkeypatch, settings: ProjectSettings) -> None:
    manager = ProjectSettingsManager()
    manager._settings = settings
    monkeypatch.setattr(ProjectSettingsManager, "_instance", manager)


def test_project_file_watcher_initial_scan_registers_plugin_assets(tmp_path: Path) -> None:
    texture_path = tmp_path / "Textures" / "Albedo.png"
    texture_path.parent.mkdir()
    texture_path.write_bytes(b"png")
    texture_path.with_name(texture_path.name + ".meta").write_text(
        '{"uuid": "texture-scan-uuid"}',
        encoding="utf-8",
    )

    rm = RecordingResourceManager()
    preloader = PluginPreLoader(TextureImportPlugin(), rm)
    watcher = ProjectFileWatcher()
    watcher.register_processor(preloader)

    watcher._project_path = str(tmp_path)
    watcher._scan_directory(str(tmp_path))

    assert [result.resource_type for result in rm.registered] == ["texture"]
    assert rm.registered[0].path == str(texture_path)
    assert rm.registered[0].uuid == "texture-scan-uuid"
    assert rm.reloaded == []
    assert preloader.get_tracked_files() == {str(texture_path): {"texture-scan-uuid"}}
    assert watcher.watched_files == {
        str(texture_path),
        str(texture_path.with_name(texture_path.name + ".meta")),
    }


def test_project_file_watcher_registers_stdlib_pipeline_and_reports_user_collision(
    tmp_path: Path, monkeypatch,
) -> None:
    from termin.default_assets.render.pipeline_plugin import PipelineImportPlugin
    from termin.default_assets.resource_manager import DefaultResourceManager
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
    _set_project_settings(monkeypatch, ProjectSettings())

    manager = DefaultResourceManager()
    watcher = ProjectFileWatcher()
    preloader = PluginPreLoader(PipelineImportPlugin(), manager)
    watcher.register_processor(preloader)
    try:
        manager.register_builtin_pipelines()
        assert manager.get_pipeline_asset("DeferredPrototype") is None
        watcher._project_path = str(tmp_path)
        watcher._scan_directory(str(tmp_path))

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
    finally:
        manager.clear_runtime_state()


def test_project_file_watcher_initial_scan_persists_missing_asset_identity(
    tmp_path: Path,
) -> None:
    texture_path = tmp_path / "Textures" / "Imported.png"
    texture_path.parent.mkdir()
    texture_path.write_bytes(b"png")

    rm = RecordingResourceManager()
    preloader = PluginPreLoader(TextureImportPlugin(), rm)
    watcher = ProjectFileWatcher()
    watcher.register_processor(preloader)

    watcher._project_path = str(tmp_path)
    watcher._scan_directory(str(tmp_path))

    assert len(rm.registered) == 1
    generated_uuid = rm.registered[0].uuid
    assert generated_uuid
    assert read_spec_file(str(texture_path)) == {"uuid": generated_uuid}
    assert rm.reloaded == []
    assert preloader.get_tracked_files() == {str(texture_path): {generated_uuid}}
    assert watcher.watched_files == {
        str(texture_path),
        str(texture_path.with_name(texture_path.name + ".meta")),
    }


def test_project_file_watcher_initial_scan_ignores_project_setting_paths(tmp_path: Path, monkeypatch) -> None:
    _set_project_settings(
        monkeypatch,
        ProjectSettings(ignored_resource_paths=["Ignored", "LooseIgnored.png"]),
    )

    keep_path = tmp_path / "Textures" / "Keep.png"
    keep_path.parent.mkdir()
    keep_path.write_bytes(b"png")
    keep_path.with_name(keep_path.name + ".meta").write_text(
        '{"uuid": "keep-texture-uuid"}',
        encoding="utf-8",
    )

    ignored_dir_path = tmp_path / "Ignored" / "Skip.png"
    ignored_dir_path.parent.mkdir()
    ignored_dir_path.write_bytes(b"png")
    ignored_dir_path.with_name(ignored_dir_path.name + ".meta").write_text(
        '{"uuid": "ignored-dir-texture-uuid"}',
        encoding="utf-8",
    )

    ignored_file_path = tmp_path / "LooseIgnored.png"
    ignored_file_path.write_bytes(b"png")
    ignored_file_path.with_name(ignored_file_path.name + ".meta").write_text(
        '{"uuid": "ignored-file-texture-uuid"}',
        encoding="utf-8",
    )

    rm = RecordingResourceManager()
    preloader = PluginPreLoader(TextureImportPlugin(), rm)
    watcher = ProjectFileWatcher()
    watcher.register_processor(preloader)

    watcher._project_path = str(tmp_path)
    watcher._scan_directory(str(tmp_path))

    assert [result.path for result in rm.registered] == [str(keep_path)]
    assert preloader.get_tracked_files() == {str(keep_path): {"keep-texture-uuid"}}


def test_project_file_watcher_initial_scan_ignores_python_files_in_project_setting_paths(
    tmp_path: Path,
    monkeypatch,
) -> None:
    _set_project_settings(monkeypatch, ProjectSettings(ignored_resource_paths=["tests"]))

    script_path = tmp_path / "Scripts" / "PlayerComponent.py"
    script_path.parent.mkdir()
    script_path.write_text("class PlayerComponent: pass\n", encoding="utf-8")

    test_script_path = tmp_path / "tests" / "test_player_component.py"
    test_script_path.parent.mkdir()
    test_script_path.write_text("class TestOnlyComponent: pass\n", encoding="utf-8")

    processor = RecordingPythonPreLoader()
    watcher = ProjectFileWatcher()
    watcher.register_processor(processor)

    watcher._project_path = str(tmp_path)
    watcher._scan_directory(str(tmp_path))

    assert watcher.watched_files == {str(script_path)}


def test_project_file_watcher_rescan_removes_newly_ignored_plugin_asset(tmp_path: Path, monkeypatch) -> None:
    _set_project_settings(monkeypatch, ProjectSettings())

    texture_path = tmp_path / "Generated" / "Albedo.png"
    texture_path.parent.mkdir()
    texture_path.write_bytes(b"png")
    texture_path.with_name(texture_path.name + ".meta").write_text(
        '{"uuid": "texture-generated-uuid"}',
        encoding="utf-8",
    )

    rm = RecordingResourceManager()
    preloader = PluginPreLoader(TextureImportPlugin(), rm)
    watcher = ProjectFileWatcher()
    watcher.register_processor(preloader)
    watcher._project_path = str(tmp_path)
    watcher._scan_directory(str(tmp_path))

    assert str(texture_path) in watcher.watched_files
    assert preloader.get_tracked_files() == {str(texture_path): {"texture-generated-uuid"}}

    _set_project_settings(monkeypatch, ProjectSettings(ignored_resource_paths=["Generated"]))
    watcher.rescan()

    assert str(texture_path) not in watcher.watched_files
    assert preloader.get_tracked_files() == {}
    assert [result.path for result in rm.unregistered] == [str(texture_path)]
    assert rm.external_assets.removed_paths == []


def test_project_file_watcher_rescan_preserves_existing_plugin_asset(tmp_path: Path, monkeypatch) -> None:
    _set_project_settings(monkeypatch, ProjectSettings())

    texture_path = tmp_path / "Textures" / "Stable.png"
    texture_path.parent.mkdir()
    texture_path.write_bytes(b"png")
    texture_path.with_name(texture_path.name + ".meta").write_text(
        '{"uuid": "texture-stable-uuid"}',
        encoding="utf-8",
    )

    rm = RecordingResourceManager()
    preloader = PluginPreLoader(TextureImportPlugin(), rm)
    watcher = ProjectFileWatcher()
    watcher.register_processor(preloader)
    watcher._project_path = str(tmp_path)
    watcher._scan_directory(str(tmp_path))

    registered_before = list(rm.registered)
    reloaded_before = list(rm.reloaded)

    watcher.rescan()

    assert watcher.watched_files == {
        str(texture_path),
        str(texture_path.with_name(texture_path.name + ".meta")),
    }
    assert preloader.get_tracked_files() == {str(texture_path): {"texture-stable-uuid"}}
    assert rm.registered == registered_before
    assert rm.reloaded == reloaded_before
    assert rm.unregistered == []
    assert rm.external_assets.removed_paths == []


def test_project_file_watcher_registers_asset_once_after_create_modify_burst(
    tmp_path: Path,
    monkeypatch,
) -> None:
    texture_path = tmp_path / "Albedo.png"
    meta_path = tmp_path / "Albedo.png.meta"
    texture_path.write_bytes(b"png")
    meta_path.write_text('{"uuid": "texture-created-uuid"}', encoding="utf-8")

    rm = RecordingResourceManager()
    watcher = ProjectFileWatcher()
    preloader = PluginPreLoader(TextureImportPlugin(), rm)
    watcher.register_processor(preloader)
    now = [100.0]
    monkeypatch.setattr(watcher_module.time, "monotonic", lambda: now[0])
    for path in (meta_path, texture_path):
        watcher._enqueue_change(str(path), "created")
        watcher._enqueue_change(str(path), "modified")
    now[0] += 1.0
    watcher.poll()

    assert [result.uuid for result in rm.registered] == ["texture-created-uuid"]
    assert rm.registered[0].path == str(texture_path)
    assert rm.reloaded == []
    assert preloader.get_tracked_files() == {str(texture_path): {"texture-created-uuid"}}
    assert watcher.watched_files == {str(texture_path), str(meta_path)}

    replacement_path = tmp_path / "replacement.tmp"
    replacement_path.write_bytes(b"replacement")
    replacement_path.replace(texture_path)
    watcher._enqueue_change(str(texture_path), "created")
    now[0] += 1.0
    watcher.poll()

    assert len(rm.registered) == 1
    assert [result.uuid for result in rm.reloaded] == ["texture-created-uuid"]


def test_project_file_watcher_retries_registration_when_invalid_sidecar_is_fixed(
    tmp_path: Path,
    monkeypatch,
) -> None:
    texture_path = tmp_path / "Albedo.png"
    meta_path = tmp_path / "Albedo.png.meta"
    texture_path.write_bytes(b"png")
    meta_path.write_text("[]", encoding="utf-8")
    messages: list[str] = []
    monkeypatch.setattr(watcher_module.log, "info", messages.append)

    rm = RecordingResourceManager()
    watcher = ProjectFileWatcher()
    preloader = PluginPreLoader(TextureImportPlugin(), rm)
    watcher.register_processor(preloader)
    _queue_change(watcher, texture_path, "created")
    watcher.poll()

    assert rm.registered == []
    assert preloader.get_tracked_files() == {}
    assert any("[AssetLoad] end operation=add type=texture status=failed" in msg for msg in messages)

    meta_path.write_text('{"uuid": "recovered-uuid"}', encoding="utf-8")
    _queue_change(watcher, meta_path, "modified")
    watcher.poll()

    assert [result.uuid for result in rm.registered] == ["recovered-uuid"]
    assert preloader.get_tracked_files() == {str(texture_path): {"recovered-uuid"}}
    assert any("[AssetLoad] end operation=meta-reload type=texture status=ok" in msg for msg in messages)


def test_project_file_watcher_modified_file_reloads_plugin_asset(tmp_path: Path) -> None:
    texture_path = tmp_path / "Albedo.png"
    texture_path.write_bytes(b"png")
    texture_path.with_name(texture_path.name + ".meta").write_text(
        '{"uuid": "texture-modified-uuid"}',
        encoding="utf-8",
    )

    rm = RecordingResourceManager()
    watcher = ProjectFileWatcher()
    preloader = PluginPreLoader(TextureImportPlugin(), rm)
    watcher.register_processor(preloader)
    preloader.on_file_added(str(texture_path))
    rm.registered.clear()
    _queue_change(watcher, texture_path, "modified")

    watcher.poll()

    assert rm.registered == []
    assert [result.uuid for result in rm.reloaded] == ["texture-modified-uuid"]
    assert rm.reloaded[0].path == str(texture_path)


def test_project_file_watcher_meta_change_reloads_resource_file(
    tmp_path: Path,
    monkeypatch,
) -> None:
    texture_path = tmp_path / "Albedo.png"
    meta_path = tmp_path / "Albedo.png.meta"
    texture_path.write_bytes(b"png")
    meta_path.write_text('{"uuid": "texture-meta-uuid"}', encoding="utf-8")

    rm = RecordingResourceManager()
    watcher = ProjectFileWatcher()
    preloader = PluginPreLoader(TextureImportPlugin(), rm)
    watcher.register_processor(preloader)
    preloader.on_file_added(str(texture_path))
    rm.registered.clear()
    messages: list[str] = []
    monkeypatch.setattr(watcher_module.log, "info", messages.append)
    _queue_change(watcher, meta_path, "modified")

    watcher.poll()

    assert rm.registered == []
    assert [result.uuid for result in rm.reloaded] == ["texture-meta-uuid"]
    assert rm.reloaded[0].path == str(texture_path)
    meta_messages = [
        message for message in messages if "operation=meta-reload" in message
    ]
    assert len(meta_messages) == 2
    assert meta_messages[0].startswith("[AssetLoad] begin")
    assert meta_messages[1].startswith("[AssetLoad] end")
    assert "status=ok" in meta_messages[1]


def test_project_file_watcher_deleted_file_clears_plugin_tracking(tmp_path: Path) -> None:
    texture_path = tmp_path / "Albedo.png"
    texture_path.write_bytes(b"png")
    texture_path.with_name(texture_path.name + ".meta").write_text('{"uuid": "texture-deleted-uuid"}', encoding="utf-8")

    rm = RecordingResourceManager()
    preloader = PluginPreLoader(TextureImportPlugin(), rm)
    watcher = ProjectFileWatcher()
    watcher.register_processor(preloader)
    preloader.on_file_added(str(texture_path))

    assert preloader.get_tracked_files() == {str(texture_path): {"texture-deleted-uuid"}}

    texture_path.unlink()
    _queue_change(watcher, texture_path, "deleted")

    watcher.poll()

    assert preloader.get_tracked_files() == {}
    assert [result.path for result in rm.unregistered] == [str(texture_path)]

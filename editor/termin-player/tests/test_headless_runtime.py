import json
import os
import subprocess
import sys
import gc
from pathlib import Path

import pytest

import termin.project_modules.runtime as modules_runtime
from termin.project_modules import runtime_scene
from termin.player.headless import HeadlessRuntime, HeadlessRuntimeError
from termin.player.project_runtime_support import (
    ProjectRuntimeSupportError,
    load_project_modules,
)
from termin.physics_components import PhysicsWorldComponent
from termin.scene import PythonComponent
from termin.engine import create_scene, scene_ext_attached_names
from termin.render import SCENE_EXT_TYPE_RENDER_MOUNT, SCENE_EXT_TYPE_RENDER_STATE, RenderLifecycleComponent
from termin.render_framework import tc_pipeline_registry_count


class HeadlessCounterComponent(RenderLifecycleComponent):
    def __init__(self):
        super().__init__()
        self.start_count = 0
        self.update_count = 0
        self.late_update_count = 0
        self.last_dt = 0.0
        self.render_events = []

    def on_render_attach(self, context) -> None:
        self.render_events.append("attach")

    def prepare_render(self, context) -> None:
        self.render_events.append("prepare")

    def on_render_detach(self, context) -> None:
        self.render_events.append("detach")

    def start(self) -> None:
        self.start_count += 1

    def update(self, dt: float) -> None:
        self.update_count += 1
        self.last_dt = dt

    def late_update(self, dt: float) -> None:
        self.late_update_count += 1
        self.last_dt = dt


class HeadlessQuitComponent(PythonComponent):
    def __init__(self):
        super().__init__()
        self.update_count = 0

    def update(self, dt: float) -> None:
        from termin.player import request_quit

        self.update_count += 1
        if self.update_count >= 3:
            request_quit(7)


@pytest.fixture(scope="module", autouse=True)
def _publish_test_components():
    import termin.bootstrap
    from termin.scene import publish_python_components

    termin.bootstrap.bootstrap_player()
    publish_python_components(
        [HeadlessCounterComponent, HeadlessQuitComponent],
        owner="termin-player-tests",
    )
    yield
    termin.bootstrap.shutdown_player()


def _write_scene_with_component(project_path: Path, scene_name: str = "Main.scene") -> None:
    source_scene = create_scene("source", extensions=[])
    entity = source_scene.create_entity("Counter")
    entity.add_component(HeadlessCounterComponent())
    try:
        scene_data = source_scene.serialize()
    finally:
        source_scene.destroy()

    (project_path / scene_name).write_text(
        json.dumps({"scene": scene_data}),
        encoding="utf-8",
    )


def _write_scene_with_quit_component(
    project_path: Path,
    scene_name: str = "Main.scene",
) -> None:
    source_scene = create_scene("source", extensions=[])
    entity = source_scene.create_entity("Quitter")
    entity.add_component(HeadlessQuitComponent())
    try:
        scene_data = source_scene.serialize()
    finally:
        source_scene.destroy()

    (project_path / scene_name).write_text(
        json.dumps({"scene": scene_data}),
        encoding="utf-8",
    )


def _write_scene_with_physics_world(
    project_path: Path,
    scene_name: str = "Main.scene",
) -> None:
    source_scene = create_scene("source", extensions=[])
    entity = source_scene.create_entity("Physics")
    entity.add_component(PhysicsWorldComponent())
    try:
        scene_data = source_scene.serialize()
    finally:
        source_scene.destroy()

    (project_path / scene_name).write_text(
        json.dumps({"scene": scene_data}),
        encoding="utf-8",
    )


def _write_hot_reload_project(project_path: Path) -> None:
    (project_path / "gameplay").mkdir()
    (project_path / "gameplay.pymodule").write_text(
        "\n".join(
            [
                "name: gameplay",
                "type: python",
                "root: .",
                "packages: [gameplay]",
                "",
            ]
        ),
        encoding="utf-8",
    )
    (project_path / "gameplay" / "__init__.py").write_text(
        "from .components import HotReloadProbeComponent\n",
        encoding="utf-8",
    )
    _write_hot_reload_component_sources(project_path, step=1, mtime=1_800_000_001)
    (project_path / "Main.scene").write_text(
        json.dumps(
            {
                "scene": {
                    "entities": [
                        {
                            "uuid": "00000000-0000-0000-7000-000000000001",
                            "name": "Probe",
                            "priority": 0,
                            "visible": True,
                            "enabled": True,
                            "pickable": True,
                            "selectable": True,
                            "layer": 0,
                            "flags": 0,
                            "pose": {
                                "position": [0, 0, 0],
                                "rotation": [0, 0, 0, 1],
                            },
                            "scale": [1, 1, 1],
                            "components": [
                                {
                                    "type": "HotReloadProbeComponent",
                                    "data": {"value": 5},
                                }
                            ],
                        }
                    ]
                }
            }
        ),
        encoding="utf-8",
    )


def _write_world_controller_project(project_path: Path) -> None:
    (project_path / "gameplay").mkdir()
    (project_path / "gameplay.pymodule").write_text(
        "\n".join(
            [
                "name: gameplay",
                "type: python",
                "root: .",
                "packages: [gameplay]",
                "",
            ]
        ),
        encoding="utf-8",
    )
    (project_path / "gameplay" / "__init__.py").write_text(
        "\n".join(
            [
                "from termin.engine import WorldController, require_world_context",
                "from termin.scene import PythonComponent",
                "",
                "EVENTS = []",
                "",
                "class HeadlessDirector(WorldController):",
                "    def start(self, context):",
                "        EVENTS.append('controller:start')",
                "",
                "    def stop(self, context):",
                "        EVENTS.append('controller:stop')",
                "",
                "    def __del__(self):",
                "        EVENTS.append('controller:destroy')",
                "",
                "class HeadlessSessionProbe(PythonComponent):",
                "    def on_added(self):",
                "        context = require_world_context(self.scene, 'HeadlessSessionProbe.on_added')",
                "        controller = context.controller",
                "        EVENTS.append('component:added:' + controller.__class__.__name__)",
                "",
                "    def on_scene_active(self):",
                "        require_world_context(self.scene, 'HeadlessSessionProbe.on_scene_active')",
                "        EVENTS.append('component:active')",
                "",
                "    def update(self, dt):",
                "        EVENTS.append('component:update')",
                "",
                "    def on_scene_inactive(self):",
                "        EVENTS.append('component:inactive')",
                "",
                "    def on_destroy(self):",
                "        EVENTS.append('component:destroy')",
                "",
            ]
        ),
        encoding="utf-8",
    )
    (project_path / "project_settings").mkdir()
    (project_path / "project_settings" / "project.json").write_text(
        json.dumps(
            {
                "world_controller": {
                    "module": "gameplay",
                    "type": "HeadlessDirector",
                }
            }
        ),
        encoding="utf-8",
    )
    (project_path / "Main.scene").write_text(
        json.dumps(
            {
                "scene": {
                    "entities": [
                        {
                            "uuid": "00000000-0000-0000-7000-000000000010",
                            "name": "SessionProbe",
                            "components": [
                                {
                                    "type": "HeadlessSessionProbe",
                                    "data": {},
                                }
                            ],
                        }
                    ]
                }
            }
        ),
        encoding="utf-8",
    )


def _write_hot_reload_component_sources(project_path: Path, *, step: int, mtime: int) -> None:
    package = project_path / "gameplay"
    version_path = package / "version.py"
    component_path = package / "components.py"

    version_path.write_text(f"STEP = {step}\n", encoding="utf-8")
    component_path.write_text(
        "\n".join(
            [
                "from termin.inspect import InspectField",
                "from termin.scene import PythonComponent",
                "from .version import STEP",
                "",
                "",
                "class HotReloadProbeComponent(PythonComponent):",
                "    inspect_fields = {",
                "        'value': InspectField(path='value', label='Value', kind='int'),",
                "    }",
                "",
                "    def __init__(self):",
                "        super().__init__()",
                "        self.value = 0",
                "        self.step = STEP",
                "",
                "    def update(self, dt: float) -> None:",
                "        self.value += STEP",
                "        self.step = STEP",
                "",
            ]
        ),
        encoding="utf-8",
    )
    os.utime(version_path, (mtime, mtime))
    os.utime(component_path, (mtime, mtime))


def _write_broken_hot_reload_component_source(project_path: Path, *, mtime: int) -> None:
    component_path = project_path / "gameplay" / "components.py"
    component_path.write_text(
        "\n".join(
            [
                "from termin.scene import PythonComponent",
                "",
                "",
                "class HotReloadProbeComponent(PythonComponent):",
                "    def update(self, dt: float) -> None:",
                "        self.value += ",
                "",
            ]
        ),
        encoding="utf-8",
    )
    os.utime(component_path, (mtime, mtime))


def _reset_project_modules_runtime() -> None:
    runtime = modules_runtime._instance
    if runtime is not None:
        for record in runtime.records():
            if record.state.name == "Loaded":
                runtime.unload_module(record.id)
    modules_runtime._instance = None


def _install_project_modules_runtime_without_venv() -> None:
    _reset_project_modules_runtime()
    modules_runtime._instance = modules_runtime.ProjectModulesRuntime(
        use_project_venv=False
    )


def test_python_module_load_discovers_components_without_descriptor_list(tmp_path: Path) -> None:
    _install_project_modules_runtime_without_venv()
    _write_hot_reload_project(tmp_path)

    try:
        project_modules = modules_runtime.get_project_modules_runtime()

        assert project_modules.load_project(tmp_path), project_modules.last_error
        record = project_modules.find("gameplay")
        assert record is not None
        assert record.state.name == "Loaded"
    finally:
        _reset_project_modules_runtime()


def test_headless_runtime_republishes_preimported_component_in_second_session(
    tmp_path: Path,
) -> None:
    _write_hot_reload_project(tmp_path)
    script = """
import sys
from pathlib import Path

from termin.player import HeadlessRuntime
from termin.scene import ComponentRegistry

project = Path(sys.argv[1])
sys.path.insert(0, str(project))
from gameplay import components

component_name = "HotReloadProbeComponent"


def run_session():
    runtime = HeadlessRuntime(project, "Main.scene", load_assets=False)
    try:
        runtime.initialize()
        registry = ComponentRegistry.instance()
        component_class = sys.modules["gameplay.components"].HotReloadProbeComponent
        assert registry.get_class(component_name) is component_class
        assert registry.get_info(component_name)["owner"] == "gameplay"
        component = runtime.scene.find_entity_by_name("Probe").get_python_component(component_name)
        assert type(component) is component_class
        initial_value = component.value
        runtime.step(0.01)
        assert component.value == initial_value + 1
        del component
    finally:
        runtime.shutdown()
    assert ComponentRegistry.instance().get_class(component_name) is None
    return component_class


for session in range(2):
    assert run_session() is components.HotReloadProbeComponent, session
    assert sys.modules["gameplay.components"] is components

# The application can also evict its own modules. An old imported class
# held by the application must not shadow the new project import.
for name in ("gameplay.components", "gameplay.version", "gameplay"):
    del sys.modules[name]
assert run_session() is not components.HotReloadProbeComponent
assert "gameplay" not in sys.modules
assert "gameplay.components" not in sys.modules
"""
    result = subprocess.run(
        [
            sys.executable,
            "--termin-overlay",
            os.environ["TERMIN_PYTHON_OVERLAY"],
            "-c",
            script,
            str(tmp_path),
        ],
        check=False,
        text=True,
        capture_output=True,
    )
    assert result.returncode == 0, result.stdout + result.stderr


def test_headless_runtime_reloads_python_module_component_in_live_scene(tmp_path: Path) -> None:
    from termin.engine import SceneManager, scene as engine_scene

    _install_project_modules_runtime_without_venv()
    _write_hot_reload_project(tmp_path)
    scene_manager = SceneManager()
    runtime = HeadlessRuntime(
        tmp_path,
        "Main.scene",
        load_modules=True,
        load_assets=False,
        register_builtin_resources=False,
        scene_manager=scene_manager,
        manage_bootstrap=False,
    )
    scene_key = engine_scene.SceneKey("Main.scene", engine_scene.SceneRole.RUNTIME)

    try:
        runtime.initialize()
        # The headless host explicitly registers the live scene with its
        # injected SceneManager before enabling reload synchronization.
        scene_manager.register_scene(scene_key, runtime.scene.scene_handle())
        components = runtime.scene.get_components_of_type("HotReloadProbeComponent")
        assert len(components) == 1
        component = components[0]
        assert component.value == 6
        assert component.step == 1
        assert runtime.scene.get_component_type_counts().get("UnknownComponent") is None

        runtime.run_frames(frames=1, dt=0.01)
        assert component.value == 7
        del component
        del components
        gc.collect()

        _write_hot_reload_component_sources(tmp_path, step=10, mtime=1_800_000_010)

        project_modules = modules_runtime.get_project_modules_runtime()
        assert project_modules.reload_module("gameplay"), project_modules.last_error

        reloaded_components = runtime.scene.get_components_of_type("HotReloadProbeComponent")
        assert len(reloaded_components) == 1
        reloaded = reloaded_components[0]
        assert reloaded.value == 7
        assert reloaded.step == 10
        assert runtime.scene.get_component_type_counts().get("UnknownComponent") is None

        runtime.run_frames(frames=1, dt=0.01)
        assert reloaded.value == 17
        assert reloaded.step == 10
        del reloaded
        del reloaded_components
        gc.collect()
    finally:
        scene_manager.unregister_scene(scene_key)
        runtime.shutdown()
        _reset_project_modules_runtime()


def test_headless_runtime_keeps_unknown_component_after_failed_python_reload(
    tmp_path: Path,
) -> None:
    from termin.engine import SceneManager, scene as engine_scene

    _install_project_modules_runtime_without_venv()
    _write_hot_reload_project(tmp_path)
    scene_manager = SceneManager()
    runtime = HeadlessRuntime(
        tmp_path,
        "Main.scene",
        load_modules=True,
        load_assets=False,
        register_builtin_resources=False,
        scene_manager=scene_manager,
        manage_bootstrap=False,
    )
    scene_key = engine_scene.SceneKey("Main.scene", engine_scene.SceneRole.RUNTIME)

    try:
        runtime.initialize()
        scene_manager.register_scene(scene_key, runtime.scene.scene_handle())

        components = runtime.scene.get_components_of_type("HotReloadProbeComponent")
        assert len(components) == 1
        runtime.run_frames(frames=1, dt=0.01)
        assert components[0].value == 7
        del components
        gc.collect()

        _write_broken_hot_reload_component_source(tmp_path, mtime=1_800_000_020)

        project_modules = modules_runtime.get_project_modules_runtime()
        assert not project_modules.reload_module("gameplay")
        record = project_modules.find("gameplay")
        assert record is not None
        assert record.state.name == "Failed"
        assert "Failed to import package 'gameplay'" in project_modules.last_error
        assert runtime.scene.get_component_type_counts().get("HotReloadProbeComponent") is None
        assert runtime.scene.get_component_type_counts().get("UnknownComponent") == 1

        _write_hot_reload_component_sources(tmp_path, step=10, mtime=1_800_000_030)

        assert project_modules.reload_module("gameplay"), project_modules.last_error
        reloaded_components = runtime.scene.get_components_of_type("HotReloadProbeComponent")
        assert len(reloaded_components) == 1
        reloaded = reloaded_components[0]
        assert reloaded.value == 7
        assert reloaded.step == 10
        assert runtime.scene.get_component_type_counts().get("UnknownComponent") is None

        runtime.run_frames(frames=1, dt=0.01)
        assert reloaded.value == 17
        del reloaded
        del reloaded_components
        gc.collect()
    finally:
        scene_manager.unregister_scene(scene_key)
        runtime.shutdown()
        _reset_project_modules_runtime()


def test_repeated_python_reload_is_serialized_with_active_scene_ticks(tmp_path: Path) -> None:
    from termin.engine import SceneManager, scene as engine_scene

    _install_project_modules_runtime_without_venv()
    _write_hot_reload_project(tmp_path)
    scene_manager = SceneManager()
    runtime = HeadlessRuntime(
        tmp_path,
        "Main.scene",
        load_modules=True,
        load_assets=False,
        register_builtin_resources=False,
        scene_manager=scene_manager,
        manage_bootstrap=False,
    )
    scene_key = engine_scene.SceneKey("Main.scene", engine_scene.SceneRole.RUNTIME)

    try:
        runtime.initialize()
        scene_manager.register_scene(scene_key, runtime.scene.scene_handle())
        project_modules = modules_runtime.get_project_modules_runtime()
        expected_value = 6
        active_step = 1

        for next_step in (2, 3, 4):
            components = runtime.scene.get_components_of_type("HotReloadProbeComponent")
            assert len(components) == 1
            component = components[0]
            runtime.run_frames(frames=2, dt=0.01)
            expected_value += active_step * 2
            assert component.value == expected_value
            del component
            del components
            gc.collect()

            _write_hot_reload_component_sources(
                tmp_path,
                step=next_step,
                mtime=1_800_000_100 + next_step,
            )
            assert project_modules.reload_module("gameplay"), project_modules.last_error
            active_step = next_step

        final_components = runtime.scene.get_components_of_type("HotReloadProbeComponent")
        assert len(final_components) == 1
        assert final_components[0].step == 4
        assert final_components[0].value == expected_value
        del final_components
        gc.collect()
    finally:
        scene_manager.unregister_scene(scene_key)
        runtime.shutdown()
        _reset_project_modules_runtime()


def test_headless_runtime_hosts_selected_world_controller_and_scene_context(
    tmp_path: Path,
) -> None:
    _install_project_modules_runtime_without_venv()
    _write_world_controller_project(tmp_path)
    runtime = HeadlessRuntime(
        tmp_path,
        "Main.scene",
        load_modules=True,
        load_assets=False,
        register_builtin_resources=False,
        manage_bootstrap=False,
    )

    try:
        runtime.initialize()
        import gameplay

        assert gameplay.EVENTS == [
            "controller:start",
            "component:added:HeadlessDirector",
            "component:active",
            "component:update",
        ]
        runtime.step(0.01)
        assert gameplay.EVENTS[-1] == "component:update"

        runtime.shutdown()
        assert gameplay.EVENTS == [
            "controller:start",
            "component:added:HeadlessDirector",
            "component:active",
            "component:update",
            "component:update",
            "component:inactive",
            "controller:stop",
            "controller:destroy",
            "component:destroy",
        ]
    finally:
        runtime.shutdown()
        _reset_project_modules_runtime()


def test_headless_runtime_rejects_invalid_world_controller_selection_cleanly(
    tmp_path: Path,
) -> None:
    (tmp_path / "project_settings").mkdir()
    (tmp_path / "project_settings" / "project.json").write_text(
        json.dumps(
            {
                "world_controller": {
                    "module": "missing-module",
                    "type": "MissingDirector",
                }
            }
        ),
        encoding="utf-8",
    )
    (tmp_path / "Main.scene").write_text(
        json.dumps({"scene": {"entities": []}}),
        encoding="utf-8",
    )
    runtime = HeadlessRuntime(
        tmp_path,
        "Main.scene",
        load_modules=False,
        load_assets=False,
        register_builtin_resources=False,
        manage_bootstrap=False,
    )

    with pytest.raises(RuntimeError, match="failed to create selected WorldController"):
        runtime.initialize()

    assert runtime.scene is None
    assert runtime._engine is None
    assert not runtime._session_started


def test_headless_runtime_rotates_primary_scenes_without_rendering_frames(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch,
) -> None:
    from termin.engine import require_world_context, scene as engine_scene

    installations = []
    install = runtime_scene.install_project_scene_provider

    def capture_provider(engine, path, **options):
        assert engine.has_runtime_session
        assert not engine.runtime_scenes()
        installations.append((path, options))
        install(engine, path, **options)

    monkeypatch.setattr(runtime_scene, "install_project_scene_provider", capture_provider)

    (tmp_path / "Main.scene").write_text(
        json.dumps({"scene": {"entities": []}}),
        encoding="utf-8",
    )
    # A missing GPU asset cannot block a simulation transition. Its owning
    # renderer and the camera must still be available in the second scene.
    secondary = {"entities": [{
        "name": "Surface", "uuid": "surface",
        "components": [{"type": "MeshRenderer", "data": {
            "material": {"type": "uuid", "kind": "tc_material", "uuid": "unloaded-material"},
        }}],
        "children": [{"name": "Camera", "uuid": "camera", "components": [
            {"type": "CameraComponent", "data": {"fov_y_degrees": 53.0}},
            {"type": "OrbitCameraController", "data": {"min_radius": 1.75}},
        ]}],
    }]}
    (tmp_path / "Secondary.scene").write_text(json.dumps({"scene": secondary}), encoding="utf-8")
    runtime = HeadlessRuntime(
        tmp_path,
        "Main.scene",
        load_modules=False,
        load_assets=False,
        register_builtin_resources=False,
        manage_bootstrap=False,
    )

    try:
        runtime.initialize()
        engine = runtime._engine
        second_key = engine_scene.SceneKey("Secondary.scene", engine_scene.SceneRole.RUNTIME)
        first = runtime.scene
        assert len(engine.runtime_scenes()) == 1
        context = require_world_context(first, "headless transition test")

        assert context.transition_to("Secondary.scene")
        assert engine.scene_manager.get_scene(second_key) is None
        runtime.step(0.0)
        second = engine.scene_manager.get_scene(second_key)
        assert second is not None
        camera = second.get_entity("camera")
        assert camera.get_tc_component("CameraComponent").require_field("fov_y_degrees") == pytest.approx(53.)
        assert camera.get_tc_component("OrbitCameraController").require_field("min_radius") == pytest.approx(1.75)
        assert second.get_entity("surface").has_tc_component("MeshRenderer")
        assert context.primary_scene.name == "Secondary.scene"
        assert runtime.scene_name == "Secondary.scene"
        assert engine.scene_manager.key_of(runtime.scene) == second_key
        assert len(engine.runtime_scenes()) == 2
        main_key = engine_scene.SceneKey("Main.scene", engine_scene.SceneRole.RUNTIME)
        assert engine.scene_manager.get_mode(main_key) == engine_scene.SceneMode.INACTIVE
        assert engine.scene_manager.get_mode(second_key) == engine_scene.SceneMode.PLAY
        assert not engine.render_topology.is_attached(first)
        assert not engine.render_topology.is_attached(second)
        assert list(engine.render_topology.viewports(second)) == []
        assert list(engine.render_topology.render_targets(second)) == []

        assert context.transition_to("Main.scene")
        runtime.step(0.0)
        assert context.primary_scene.name == "Main.scene"
        assert runtime.scene_name == "Main.scene"
        assert engine.scene_manager.key_of(runtime.scene) == main_key
        assert first.is_alive()
        assert len(engine.runtime_scenes()) == 2
        assert installations == [
            (tmp_path, {
                "extensions": runtime.scene_extensions,
                "headless": True,
                "include_render_resources": False,
            }),
        ]
        assert engine.scene_manager.get_mode(second_key) == engine_scene.SceneMode.INACTIVE
        assert not engine.render_topology.is_attached(runtime.scene)
        assert not engine.render_topology.is_attached(second)
        assert context.replace_scene("Main.scene", "Main.scene")
        runtime.step(0.0)
        assert not first.is_alive()
        assert runtime.scene.equal(context.primary_scene)
        assert runtime.scene_name == "Main.scene"
        assert not engine.render_topology.is_attached(runtime.scene)
        assert len(engine.runtime_scenes()) == 2
        assert second.is_alive()
    finally:
        runtime.shutdown()

    assert runtime.scene is None
    assert not first.is_alive()
    assert not second.is_alive()


def test_headless_runtime_ticks_scene_without_render_device_or_frames(tmp_path: Path) -> None:
    _write_scene_with_component(tmp_path)
    runtime = HeadlessRuntime(
        tmp_path,
        "Main.scene",
        load_modules=False,
        load_assets=False,
        register_builtin_resources=False,
        manage_bootstrap=False,
    )

    try:
        runtime.initialize()
        attached_exts = scene_ext_attached_names(runtime.scene)
        assert "render_mount" not in attached_exts
        assert "render_state" not in attached_exts
        assert list(runtime._engine.render_topology.viewports(runtime.scene)) == []
        assert list(runtime._engine.render_topology.render_targets(runtime.scene)) == []

        components = runtime.scene.get_components_of_type("HeadlessCounterComponent")
        assert len(components) == 1

        stats = runtime.run_frames(frames=3, dt=0.125)

        component = components[0]
        assert component.start_count == 1
        assert component.update_count == 4
        assert component.late_update_count == 4
        assert component.last_dt == pytest.approx(0.125)
        assert stats.frames == 3
        assert stats.simulated_time == pytest.approx(0.375)
        events = component.render_events
    finally:
        runtime.shutdown()
    assert events == []


@pytest.mark.parametrize("include_render_resources", [False, True])
def test_headless_runtime_keeps_serialized_lighting_without_mounting_displays(
    tmp_path: Path, include_render_resources: bool, monkeypatch,
) -> None:
    from termin.render import scene_render_mount, scene_render_state

    sidecars = []
    monkeypatch.setattr(runtime_scene, "apply_baked_lighting", lambda scene, path: sidecars.append(path))
    data = {"entities": [], "extensions": {
        "render_mount": {"render_target_configs": [{"name": "Display"}]},
        "render_state": {"lighting": {"ambient_intensity": 0.375}},
    }}
    (tmp_path / "Main.scene").write_text(json.dumps({"scene": data}), encoding="utf-8")
    runtime = HeadlessRuntime(
        tmp_path, "Main.scene", load_modules=False, load_assets=False, register_builtin_resources=False,
        include_render_resources=include_render_resources, manage_bootstrap=False,
    )

    try:
        runtime.initialize()
        assert sidecars == ([tmp_path / "Main.scene"] if include_render_resources else [])
        assert "render_state" in scene_ext_attached_names(runtime.scene)
        assert "render_mount" not in scene_ext_attached_names(runtime.scene)
        assert scene_render_state(runtime.scene).ambient_intensity == pytest.approx(0.375)
        assert scene_render_mount(runtime.scene).render_target_config_count() == 0
        assert list(runtime._engine.render_topology.viewports(runtime.scene)) == []
        assert list(runtime._engine.render_topology.render_targets(runtime.scene)) == []
    finally:
        runtime.shutdown()


@pytest.mark.parametrize("include_render_resources", [False, True])
def test_headless_runtime_preserves_authored_components(
    tmp_path: Path, include_render_resources: bool,
) -> None:
    _write_scene_with_component(tmp_path)
    scene_path = tmp_path / "Main.scene"
    document = json.loads(scene_path.read_text(encoding="utf-8"))
    components = document["scene"]["entities"][0]["components"]
    render_components = (
        "MeshComponent",
        "MeshRenderer",
        "LightComponent",
        "CameraComponent",
        "OrbitCameraController",
        "SpriteRenderer2D",
    )
    components.extend({"type": kind, "data": {}} for kind in render_components)
    scene_path.write_text(json.dumps(document), encoding="utf-8")
    runtime = HeadlessRuntime(
        tmp_path,
        "Main.scene",
        load_modules=False,
        load_assets=False,
        register_builtin_resources=False,
        include_render_resources=include_render_resources,
        manage_bootstrap=False,
    )

    try:
        runtime.initialize()
        assert runtime.run_frames(frames=2, dt=0.1).frames == 2
        counter, = runtime.scene.get_components_of_type("HeadlessCounterComponent")
        assert (counter.start_count, counter.update_count) == (1, 3)  # activation plus two ticks
        entity, = runtime.scene.serialize()["entities"]
        assert [c["type"] for c in entity["components"]] == [c["type"] for c in components]
        assert not list(runtime._engine.render_topology.viewports(runtime.scene))
        assert not list(runtime._engine.render_topology.render_targets(runtime.scene))
    finally:
        runtime.shutdown()


@pytest.mark.parametrize("include_render_resources", [False, True])
def test_headless_preserves_composed_components_without_render_targets(tmp_path: Path, include_render_resources: bool) -> None:
    from termin.scene.scene_document import new_derived_document, read_scene_document, write_scene_document
    from termin.scene.scene_overrides import FieldAddress, SceneOverrides

    base = tmp_path / "City.generated.scene"
    base.write_text(json.dumps({"scene": {
        "uuid": "city",
        "entities": [
            {"uuid": "lamp", "name": "Lamp", "components": [{"type": "HeadlessCounterComponent", "data": {}}]},
            {"uuid": "tree", "name": "Tree"},
        ],
        "extensions": {"render_mount": {"render_target_configs": [{"name": "Display"}]}, "render_state": {}},
    }}), encoding="utf-8")
    night = new_derived_document(tmp_path, "Night.scene", read_scene_document(base))
    edits = SceneOverrides(str(night.path)).set(FieldAddress("tree", None, "suppressed"), True)
    edits = edits.set(FieldAddress("lamp", None, "transform.position"), [3, 0, 0])
    edits = edits.add_component("lamp", {"type": "LightComponent", "source_id": "light", "data": {"intensity": 8.}})
    write_scene_document(night.with_overrides(edits.local))
    originals = {path: path.read_bytes() for path in (base, night.path)}

    runtime = HeadlessRuntime(
        tmp_path, night.path.name, load_modules=False, load_assets=False, register_builtin_resources=False,
        include_render_resources=include_render_resources, manage_bootstrap=False,
    )
    try:
        runtime.initialize()
        scene = runtime.scene
        assert scene.uuid == night.uuid and scene.source_path == str(night.path)
        assert scene.get_entity("tree") is None
        lamp = scene.get_entity("lamp")
        assert list(lamp.transform.local_pose().lin) == [3, 0, 0]
        counter, = scene.get_components_of_type("HeadlessCounterComponent")
        assert counter.start_count == 1
        light = lamp.get_tc_component("LightComponent")
        assert light.require_field("intensity") == 8.
        assert "render_state" in scene_ext_attached_names(scene)
        assert not list(runtime._engine.render_topology.render_targets(scene))
    finally:
        runtime.shutdown()
    assert {path: path.read_bytes() for path in originals} == originals


def test_headless_convex_hull_uses_the_same_mesh_and_offset_as_an_unfiltered_scene(tmp_path: Path) -> None:
    from termin.collision import CollisionWorld
    from termin.geombase import Ray3, Vec3

    mesh_id = "headless-offset-tetrahedron"
    (tmp_path / "Hull.obj").write_text(
        "v -1 -1 -1\nv 1 1 -1\nv 1 -1 1\nv -1 1 1\n"
        "f 1 3 2\nf 1 2 4\nf 1 4 3\nf 2 3 4\n"
    )
    (tmp_path / "Hull.obj.meta").write_text(json.dumps({"uuid": mesh_id}))
    mesh = {"type": "MeshComponent", "data": {
        "mesh": {"type": "uuid", "kind": "tc_mesh", "uuid": mesh_id},
        "mesh_offset_enabled": True, "mesh_offset_position": [3, 0, 0],
    }}
    renderer = {"type": "MeshRenderer", "data": {}}
    collider = {"type": "ColliderComponent", "data": {
        "collider_type": "ConvexHull", "convex_hull_mesh_source": "MeshComponent",
    }}
    data = {"entities": [{
        "name": "Parent", "uuid": "parent", "components": [mesh, renderer],
        "children": [{"name": "Hull", "uuid": "hull", "components": [collider, renderer, mesh]}],
    }]}
    (tmp_path / "Main.scene").write_text(json.dumps({"scene": data}))
    runtime = HeadlessRuntime(tmp_path, "Main.scene", load_modules=False, manage_bootstrap=False)

    def hit_distance(scene):
        world = CollisionWorld.from_scene(scene)
        assert not world.raycast_closest(Ray3(Vec3(0, 0, 4), Vec3(0, 0, -1))).hit()
        hit = world.raycast_closest(Ray3(Vec3(3, 0, 4), Vec3(0, 0, -1)))
        assert hit.hit()
        return hit.distance

    try:
        runtime.initialize()
        runtime.step(1 / 60)
        assert runtime.scene.count_components_of_type("MeshComponent") == 2
        assert runtime.scene.count_components_of_type("MeshRenderer") == 2
        distance = hit_distance(runtime.scene)
        reference = create_scene("unfiltered", extensions=[])
        try:
            reference.load_from_data(data)
            assert distance == pytest.approx(hit_distance(reference))
        finally:
            reference.destroy()
    finally:
        runtime.shutdown()


def test_headless_sprite_animation_advances_without_a_render_target(tmp_path: Path) -> None:
    from termin.render_components import SpriteAnimator2D, SpriteRenderer2D

    clip = tmp_path / "Hop.spriteclip"
    clip.write_text(json.dumps({
        "format": "termin.sprite-animation", "version": 1,
        "frames": [{"sprite": "first", "duration": 0.1}, {"sprite": "next", "duration": 0.25}],
    }), encoding="utf-8")
    (tmp_path / "Hop.spriteclip.meta").write_text(json.dumps({"uuid": "hop"}), encoding="utf-8")
    data = {"entities": [{
        "name": "Slime", "uuid": "slime", "components": [
            {"type": "SpriteRenderer2D", "data": {}},
            {"type": "SpriteAnimator2D", "data": {
                "autoplay": True,
                "clip": {"type": "uuid", "kind": "sprite_animation_clip", "role": "clip", "uuid": "hop"},
            }},
        ],
    }]}
    (tmp_path / "Main.scene").write_text(json.dumps({"scene": data}), encoding="utf-8")
    runtime = HeadlessRuntime(tmp_path, "Main.scene", load_modules=False, manage_bootstrap=False)
    try:
        runtime.initialize()
        slime = runtime.scene.get_entity("slime")
        animator = slime.get_component(SpriteAnimator2D)
        renderer = slime.get_component(SpriteRenderer2D)
        assert (animator.current_frame, renderer.effective_sprite_uuid) == (0, "first")
        runtime.step(0.13)
        assert (animator.current_frame, renderer.effective_sprite_uuid) == (1, "next")
        assert not list(runtime._engine.render_topology.render_targets(runtime.scene))
    finally:
        runtime.shutdown()


def test_headless_runtime_accepts_explicit_render_state(tmp_path: Path) -> None:
    (tmp_path / "Main.scene").write_text(json.dumps({"scene": {"entities": []}}), encoding="utf-8")
    runtime = HeadlessRuntime(
        tmp_path, "Main.scene", load_modules=False, load_assets=False, register_builtin_resources=False,
        scene_extensions=[SCENE_EXT_TYPE_RENDER_STATE], manage_bootstrap=False,
    )
    try:
        runtime.initialize()
        assert "render_state" in scene_ext_attached_names(runtime.scene)
        assert not list(runtime._engine.render_topology.render_targets(runtime.scene))
    finally:
        runtime.shutdown()


def test_headless_runtime_rejects_explicit_render_mount(tmp_path: Path) -> None:
    (tmp_path / "Main.scene").write_text(json.dumps({"scene": {"entities": []}}), encoding="utf-8")
    runtime = HeadlessRuntime(
        tmp_path, "Main.scene", load_modules=False, load_assets=False, register_builtin_resources=False,
        scene_extensions=[SCENE_EXT_TYPE_RENDER_MOUNT], manage_bootstrap=False,
    )
    with pytest.raises(HeadlessRuntimeError, match="render_mount"):
        runtime.initialize()
    assert runtime.scene is None


def test_headless_runtime_run_forever_stops_on_request_quit(tmp_path: Path) -> None:
    _write_scene_with_quit_component(tmp_path)
    runtime = HeadlessRuntime(
        tmp_path,
        "Main.scene",
        load_modules=False,
        load_assets=False,
        register_builtin_resources=False,
        manage_bootstrap=False,
    )

    try:
        stats = runtime.run_forever(dt=0.01, realtime=False)

        components = runtime.scene.get_components_of_type("HeadlessQuitComponent")
        assert len(components) == 1
        assert components[0].update_count == 3
        assert stats.frames == 2
        assert stats.simulated_time == pytest.approx(0.02)
        assert stats.exit_code == 7
    finally:
        runtime.shutdown()


def test_headless_runtime_attaches_collision_world_for_physics(tmp_path: Path) -> None:
    _write_scene_with_physics_world(tmp_path)
    baseline_pipeline_count = tc_pipeline_registry_count()
    runtime = HeadlessRuntime(
        tmp_path,
        "Main.scene",
        load_modules=False,
        load_assets=False,
        manage_bootstrap=False,
    )

    try:
        runtime.initialize()
        assert tc_pipeline_registry_count() == baseline_pipeline_count
        attached_exts = scene_ext_attached_names(runtime.scene)
        assert attached_exts == ["collision_world", "world_context"]

        components = runtime.scene.get_components_of_type("PhysicsWorldComponent")
        assert len(components) == 1

        runtime.run_frames(frames=1, dt=0.01)
        assert tc_pipeline_registry_count() == baseline_pipeline_count

        component = components[0]
        assert component.physics_world.collision_world() is not None
    finally:
        runtime.shutdown()


def test_headless_runtime_rejects_missing_scene(tmp_path: Path) -> None:
    runtime = HeadlessRuntime(
        tmp_path,
        "Missing.scene",
        load_modules=False,
        load_assets=False,
        register_builtin_resources=False,
        manage_bootstrap=False,
    )

    with pytest.raises(HeadlessRuntimeError, match=r"Missing\.scene"):
        runtime.initialize()
    assert runtime.scene is None
    assert runtime._engine is None
    assert not runtime._session_started


def test_failed_project_module_load_is_closed_before_the_host_rejects_startup(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    class FailedModuleRuntime:
        def __init__(self) -> None:
            self.runtime = self
            self.last_error = "injected module failure"
            self.closed = False

        def load_project(self, project_path: Path) -> bool:
            assert project_path == tmp_path
            return False

        def records(self) -> list:
            return []

        def close(self) -> bool:
            self.closed = True
            return True

    module_runtime = FailedModuleRuntime()
    monkeypatch.setattr(
        modules_runtime,
        "get_project_modules_runtime",
        lambda scene_manager=None: module_runtime,
    )

    with pytest.raises(ProjectRuntimeSupportError, match="injected module failure"):
        load_project_modules(tmp_path, log_prefix="[test]")

    assert module_runtime.closed


def test_player_cli_runs_headless_empty_scene(tmp_path: Path) -> None:
    (tmp_path / "Main.scene").write_text(
        json.dumps({"scene": {"entities": []}}),
        encoding="utf-8",
    )

    result = subprocess.run(
        [
            sys.executable,
            "-m",
            "termin.player",
            str(tmp_path),
            "--scene",
            "Main.scene",
            "--headless",
            "--frames",
            "2",
            "--dt",
            "0.01",
            "--no-assets",
            "--no-modules",
        ],
        check=False,
        text=True,
        capture_output=True,
    )

    assert result.returncode == 0, result.stderr


@pytest.mark.parametrize("dt", [float("nan"), float("inf"), -0.5])
def test_headless_rejects_invalid_timestep_before_project_setup(tmp_path, dt):
    runtime = HeadlessRuntime(tmp_path / "absent", "Main.scene")
    with pytest.raises(ValueError, match="dt must"):
        runtime.run_frames(0, dt=dt)
    with pytest.raises(ValueError, match="dt must"):
        runtime.step(dt)
    assert not runtime.initialized


@pytest.mark.parametrize("dt", ["inf", "nan", "-0.5"])
def test_headless_cli_rejects_invalid_timestep_before_project_setup(tmp_path, dt, monkeypatch, capsys):
    from termin.player.__main__ import main

    monkeypatch.setattr(sys, "argv", [
        "termin.player", str(tmp_path / "absent"), "--headless", "--frames", "0", "--dt", dt,
    ])
    with pytest.raises(SystemExit) as exc:
        main()
    assert exc.value.code == 2
    assert "--dt must" in capsys.readouterr().err

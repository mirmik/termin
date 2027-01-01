from contextlib import contextmanager
import json
import os
import subprocess
import sys
from pathlib import Path
from textwrap import dedent
from unittest.mock import Mock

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


def _runtime(project, scene="Main.scene", *, load_modules=False, load_assets=False,
             register_builtin_resources=False, **options):
    return HeadlessRuntime(
        project, scene, manage_bootstrap=False, load_modules=load_modules, load_assets=load_assets,
        register_builtin_resources=register_builtin_resources, **options,
    )


@contextmanager
def _playing(project, scene="Main.scene", **options):
    runtime = _runtime(project, scene, **options)
    try:
        runtime.initialize()
        yield runtime
    finally:
        runtime.shutdown()


def _assert_no_display(runtime):
    topology = runtime._engine.render_topology
    assert not topology.is_attached(runtime.scene)
    assert not list(topology.viewports(runtime.scene))
    assert not list(topology.render_targets(runtime.scene))


def _write_scene(project, data, name="Main.scene"):
    path = project / name
    path.write_text(json.dumps({"scene": data}), encoding="utf-8")
    return path


def _write_component_scene(project, component, extra_types=()):
    source = create_scene("source", extensions=[])
    try:
        source.create_entity("Probe").add_component(component)
        data = source.serialize()
    finally:
        source.destroy()
    components = data["entities"][0]["components"]
    components.extend({"type": kind, "data": {}} for kind in extra_types)
    _write_scene(project, data)
    return [c["type"] for c in components]


@pytest.fixture
def project_modules(monkeypatch):
    modules = modules_runtime.ProjectModulesRuntime(use_project_venv=False)
    monkeypatch.setattr(modules_runtime, "_instance", modules)
    try:
        yield modules
    finally:
        assert modules.close(), modules.last_error


def _write_gameplay(project, source, component, data):
    package = project / "gameplay"
    package.mkdir()
    (project / "gameplay.pymodule").write_text(
        "name: gameplay\ntype: python\nroot: .\npackages: [gameplay]\n", encoding="utf-8",
    )
    (package / "__init__.py").write_text(dedent(source), encoding="utf-8")
    _write_scene(project, {"entities": [{
        "uuid": "00000000-0000-0000-7000-000000000001", "name": "Probe",
        "components": [{"type": component, "data": data}],
    }]})


def _select_controller(project, module, name):
    settings = project / "project_settings"
    settings.mkdir()
    (settings / "project.json").write_text(
        json.dumps({"world_controller": {"module": module, "type": name}}), encoding="utf-8",
    )


def _write_probe(project, step, *, revision):
    # Distinct timestamps prevent bytecode reuse even for equal-length edits.
    mtime = 1_800_000_000 + revision
    package = project / "gameplay"
    version = package / "version.py"
    version.write_text(f"STEP = {step}\n", encoding="utf-8")
    component = package / "components.py"
    component.write_text(dedent("""\
        from termin.inspect import InspectField
        from termin.scene import PythonComponent
        from .version import STEP

        class HotReloadProbeComponent(PythonComponent):
            inspect_fields = {'value': InspectField(path='value', label='Value', kind='int')}

            def __init__(self):
                super().__init__()
                self.value = 0
                self.step = STEP

            def update(self, dt):
                self.value += STEP
                self.step = STEP
    """), encoding="utf-8")
    for path in (version, component):
        os.utime(path, (mtime, mtime))


@pytest.fixture
def reload_project(tmp_path):
    _write_gameplay(tmp_path, "from .components import HotReloadProbeComponent\n",
                    "HotReloadProbeComponent", {"value": 5})
    _write_probe(tmp_path, 1, revision=1)
    return tmp_path


def test_headless_runtime_republishes_preimported_component_in_second_session(reload_project):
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
        [sys.executable, "--termin-overlay", os.environ["TERMIN_PYTHON_OVERLAY"], "-c", script, reload_project],
        text=True, capture_output=True, timeout=90,
    )
    assert result.returncode == 0, result.stdout + result.stderr


@pytest.fixture
def live_player(reload_project, project_modules):
    from termin.engine import SceneManager, scene as engine_scene

    manager = SceneManager()
    key = engine_scene.SceneKey("Main.scene", engine_scene.SceneRole.RUNTIME)
    with _playing(reload_project, load_modules=True, scene_manager=manager) as player:
        # The host registers the live scene with the injected manager for reload.
        manager.register_scene(key, player.scene.scene_handle())
        try:
            assert project_modules.find("gameplay").state.name == "Loaded"
            yield player
        finally:
            manager.unregister_scene(key)
    assert project_modules.closed


def _probe_state(player):
    # Do not keep a Python reference to a component across module replacement.
    probe, = player.scene.get_components_of_type("HotReloadProbeComponent")
    assert "UnknownComponent" not in player.scene.get_component_type_counts()
    return probe.value, probe.step


def test_repeated_python_reload_is_serialized_with_active_scene_ticks(live_player, project_modules):
    # The descriptor only names the package. The first activation discovers
    # the probe and applies its initial update to the serialized value of 5.
    assert _probe_state(live_player) == (6, 1)
    value, step = 6, 1
    for revision, new_step in enumerate((10, 2, 3, 4), start=2):
        live_player.run_frames(frames=2, dt=0.01)
        value += step * 2
        assert _probe_state(live_player) == (value, step)
        _write_probe(live_player.project_path, new_step, revision=revision)
        assert project_modules.reload_module("gameplay"), project_modules.last_error
        assert _probe_state(live_player) == (value, new_step)
        step = new_step
    live_player.step(0.01)
    assert _probe_state(live_player) == (value + step, step)


def test_headless_runtime_keeps_unknown_component_after_failed_python_reload(live_player, project_modules):
    live_player.step(0.01)
    assert _probe_state(live_player) == (7, 1)
    project = live_player.project_path
    (project / "gameplay/components.py").write_text("class HotReloadProbeComponent(\n", encoding="utf-8")
    assert not project_modules.reload_module("gameplay")
    assert project_modules.find("gameplay").state.name == "Failed"
    assert "Failed to import package 'gameplay'" in project_modules.last_error
    counts = live_player.scene.get_component_type_counts()
    assert "HotReloadProbeComponent" not in counts
    assert counts["UnknownComponent"] == 1

    _write_probe(project, 10, revision=3)
    assert project_modules.reload_module("gameplay"), project_modules.last_error
    assert _probe_state(live_player) == (7, 10)
    live_player.step(0.01)
    assert _probe_state(live_player) == (17, 10)


def test_headless_runtime_hosts_selected_world_controller_and_scene_context(tmp_path, project_modules):
    _write_gameplay(tmp_path, """
        from termin.engine import WorldController, require_world_context
        from termin.scene import PythonComponent

        EVENTS = []

        class HeadlessDirector(WorldController):
            def start(self, context):
                EVENTS.append("controller:start")

            def stop(self, context):
                EVENTS.append("controller:stop")

            def __del__(self):
                EVENTS.append("controller:destroy")

        class HeadlessSessionProbe(PythonComponent):
            def on_added(self):
                context = require_world_context(self.scene, "HeadlessSessionProbe.on_added")
                EVENTS.append("component:added:" + context.controller.__class__.__name__)

            def on_scene_active(self):
                require_world_context(self.scene, "HeadlessSessionProbe.on_scene_active")
                EVENTS.append("component:active")

            def update(self, dt):
                EVENTS.append("component:update")

            def on_scene_inactive(self):
                EVENTS.append("component:inactive")

            def on_destroy(self):
                EVENTS.append("component:destroy")
    """, "HeadlessSessionProbe", {})
    _select_controller(tmp_path, "gameplay", "HeadlessDirector")
    startup = ["controller:start", "component:added:HeadlessDirector", "component:active", "component:update"]
    with _playing(tmp_path, load_modules=True) as player:
        import gameplay

        assert gameplay.EVENTS == startup
        player.step(0.01)
        assert gameplay.EVENTS == [*startup, "component:update"]

    assert project_modules.closed
    assert gameplay.EVENTS == [
        *startup, "component:update", "component:inactive", "controller:stop",
        "controller:destroy", "component:destroy",
    ]


def _assert_startup_failure(runtime, error, message):
    with pytest.raises(error, match=message):
        runtime.initialize()
    assert runtime.scene is None
    assert runtime._engine is None
    assert not runtime._session_started
    assert not runtime.initialized


def test_headless_runtime_rejects_invalid_world_controller_selection_cleanly(tmp_path):
    _select_controller(tmp_path, "missing-module", "MissingDirector")
    _write_scene(tmp_path, {"entities": []})
    _assert_startup_failure(_runtime(tmp_path), RuntimeError, "failed to create selected WorldController")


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

    _write_scene(tmp_path, {"entities": []})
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
    _write_scene(tmp_path, secondary, "Secondary.scene")
    with _playing(tmp_path) as runtime:
        engine = runtime._engine
        manager = engine.scene_manager
        first = runtime.scene
        assert len(engine.runtime_scenes()) == 1
        context = require_world_context(first, "headless transition test")
        main_key = engine_scene.SceneKey("Main.scene", engine_scene.SceneRole.RUNTIME)
        second_key = engine_scene.SceneKey("Secondary.scene", engine_scene.SceneRole.RUNTIME)

        def assert_primary(name, active, inactive):
            assert runtime.scene_name == context.primary_scene.name == name
            assert runtime.scene.equal(context.primary_scene)
            assert manager.key_of(runtime.scene) == active
            assert manager.get_mode(active) == engine_scene.SceneMode.PLAY
            assert manager.get_mode(inactive) == engine_scene.SceneMode.INACTIVE
            assert len(engine.runtime_scenes()) == 2
            _assert_no_display(runtime)
            assert not engine.render_topology.is_attached(manager.get_scene(inactive))

        assert context.transition_to("Secondary.scene")
        assert manager.get_scene(second_key) is None
        runtime.step(0.0)
        assert_primary("Secondary.scene", second_key, main_key)
        second = runtime.scene
        camera = second.get_entity("camera")
        assert camera.get_tc_component("CameraComponent").require_field("fov_y_degrees") == pytest.approx(53.)
        assert camera.get_tc_component("OrbitCameraController").require_field("min_radius") == pytest.approx(1.75)
        assert second.get_entity("surface").has_tc_component("MeshRenderer")

        assert context.transition_to("Main.scene")
        runtime.step(0.0)
        assert_primary("Main.scene", main_key, second_key)
        assert first.is_alive() and first.equal(runtime.scene)

        assert context.replace_scene("Main.scene", "Main.scene")
        runtime.step(0.0)
        assert_primary("Main.scene", main_key, second_key)
        assert not first.is_alive()
        assert second.is_alive()
        assert installations == [(tmp_path, {
            "extensions": runtime.scene_extensions, "headless": True, "include_render_resources": False,
        })]

    assert runtime.scene is None
    assert not first.is_alive()
    assert not second.is_alive()


def test_headless_project_phases_do_not_require_pipelines(tmp_path):
    from termin.project.render_phases import PROJECT_RENDER_PHASE_CAPACITY
    from termin.render import find_render_phase

    _write_component_scene(tmp_path, HeadlessCounterComponent())
    settings = tmp_path / "project_settings"
    settings.mkdir()
    slots = [""] * PROJECT_RENDER_PHASE_CAPACITY
    slots[3] = "wet.glass"
    (settings / "project.json").write_text(json.dumps({"render_phase_names": slots}), encoding="utf-8")
    with _playing(tmp_path) as runtime:
        _assert_no_display(runtime)
        assert find_render_phase("wet.glass") == 1 << 19
    assert find_render_phase("wet.glass") == 0


def test_headless_runtime_ticks_scene_without_render_device_or_frames(tmp_path):
    _write_component_scene(tmp_path, HeadlessCounterComponent())
    with _playing(tmp_path) as runtime:
        assert {"render_mount", "render_state"}.isdisjoint(scene_ext_attached_names(runtime.scene))
        _assert_no_display(runtime)
        component, = runtime.scene.get_components_of_type("HeadlessCounterComponent")
        stats = runtime.run_frames(frames=3, dt=0.125)
        assert (component.start_count, component.update_count, component.late_update_count) == (1, 4, 4)
        assert component.last_dt == pytest.approx(0.125)
        assert stats.frames == 3
        assert stats.simulated_time == pytest.approx(0.375)
        events = component.render_events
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
    scene_path = _write_scene(tmp_path, data)
    with _playing(tmp_path, include_render_resources=include_render_resources) as runtime:
        assert sidecars == ([scene_path] if include_render_resources else [])
        extensions = scene_ext_attached_names(runtime.scene)
        assert "render_state" in extensions and "render_mount" not in extensions
        assert scene_render_state(runtime.scene).ambient_intensity == pytest.approx(0.375)
        assert scene_render_mount(runtime.scene).render_target_config_count() == 0
        _assert_no_display(runtime)


@pytest.mark.parametrize("include_render_resources", [False, True])
def test_headless_runtime_preserves_authored_components(tmp_path, include_render_resources):
    types = _write_component_scene(tmp_path, HeadlessCounterComponent(), (
        "MeshComponent", "MeshRenderer", "LightComponent", "CameraComponent", "OrbitCameraController",
        "SpriteRenderer2D",
    ))
    with _playing(tmp_path, include_render_resources=include_render_resources) as runtime:
        assert runtime.run_frames(frames=2, dt=0.1).frames == 2
        counter, = runtime.scene.get_components_of_type("HeadlessCounterComponent")
        assert (counter.start_count, counter.update_count) == (1, 3)  # activation plus two ticks
        entity, = runtime.scene.serialize()["entities"]
        assert [c["type"] for c in entity["components"]] == types
        _assert_no_display(runtime)


@pytest.mark.parametrize("include_render_resources", [False, True])
def test_headless_preserves_composed_components_without_render_targets(tmp_path: Path, include_render_resources: bool) -> None:
    from termin.scene.scene_document import new_derived_document, read_scene_document, write_scene_document
    from termin.scene.scene_overrides import FieldAddress, SceneOverrides

    base = _write_scene(tmp_path, {
        "uuid": "city",
        "entities": [
            {"uuid": "lamp", "name": "Lamp", "components": [{"type": "HeadlessCounterComponent", "data": {}}]},
            {"uuid": "tree", "name": "Tree"},
        ],
        "extensions": {"render_mount": {"render_target_configs": [{"name": "Display"}]}, "render_state": {}},
    }, "City.generated.scene")
    night = new_derived_document(tmp_path, "Night.scene", read_scene_document(base))
    edits = SceneOverrides(str(night.path)).set(FieldAddress("tree", None, "suppressed"), True)
    edits = edits.set(FieldAddress("lamp", None, "transform.position"), [3, 0, 0])
    edits = edits.add_component("lamp", {"type": "LightComponent", "source_id": "light", "data": {"intensity": 8.}})
    write_scene_document(night.with_overrides(edits.local))
    originals = {path: path.read_bytes() for path in (base, night.path)}

    with _playing(tmp_path, night.path.name, include_render_resources=include_render_resources) as runtime:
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
        _assert_no_display(runtime)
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
    _write_scene(tmp_path, data)

    def hit_distance(scene):
        world = CollisionWorld.from_scene(scene)
        assert not world.raycast_closest(Ray3(Vec3(0, 0, 4), Vec3(0, 0, -1))).hit()
        hit = world.raycast_closest(Ray3(Vec3(3, 0, 4), Vec3(0, 0, -1)))
        assert hit.hit()
        return hit.distance

    with _playing(tmp_path, load_assets=True, register_builtin_resources=True) as runtime:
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
    _write_scene(tmp_path, data)
    with _playing(tmp_path, load_assets=True, register_builtin_resources=True) as runtime:
        slime = runtime.scene.get_entity("slime")
        animator = slime.get_component(SpriteAnimator2D)
        renderer = slime.get_component(SpriteRenderer2D)
        assert (animator.current_frame, renderer.effective_sprite_uuid) == (0, "first")
        runtime.step(0.13)
        assert (animator.current_frame, renderer.effective_sprite_uuid) == (1, "next")
        _assert_no_display(runtime)


def test_headless_runtime_accepts_explicit_render_state(tmp_path):
    _write_scene(tmp_path, {"entities": []})
    with _playing(tmp_path, scene_extensions=[SCENE_EXT_TYPE_RENDER_STATE]) as runtime:
        assert "render_state" in scene_ext_attached_names(runtime.scene)
        _assert_no_display(runtime)


def test_headless_runtime_rejects_explicit_render_mount(tmp_path):
    _write_scene(tmp_path, {"entities": []})
    runtime = _runtime(tmp_path, scene_extensions=[SCENE_EXT_TYPE_RENDER_MOUNT])
    _assert_startup_failure(runtime, HeadlessRuntimeError, "render_mount")


def test_headless_runtime_run_forever_stops_on_request_quit(tmp_path):
    _write_component_scene(tmp_path, HeadlessQuitComponent())
    runtime = _runtime(tmp_path)
    try:
        stats = runtime.run_forever(dt=0.01, realtime=False)
        component, = runtime.scene.get_components_of_type("HeadlessQuitComponent")
        assert component.update_count == 3
        assert stats.frames == 2
        assert stats.simulated_time == pytest.approx(0.02)
        assert stats.exit_code == 7
    finally:
        runtime.shutdown()


def test_headless_runtime_attaches_collision_world_for_physics(tmp_path):
    _write_component_scene(tmp_path, PhysicsWorldComponent())
    baseline = tc_pipeline_registry_count()
    with _playing(tmp_path, register_builtin_resources=True) as runtime:
        assert tc_pipeline_registry_count() == baseline
        assert scene_ext_attached_names(runtime.scene) == ["collision_world", "world_context"]
        component, = runtime.scene.get_components_of_type("PhysicsWorldComponent")
        runtime.step(0.01)
        assert tc_pipeline_registry_count() == baseline
        assert component.physics_world.collision_world() is not None


def test_headless_runtime_rejects_missing_scene(tmp_path):
    _assert_startup_failure(_runtime(tmp_path, "Missing.scene"), HeadlessRuntimeError, r"Missing\.scene")


def test_failed_project_module_load_is_closed_before_the_host_rejects_startup(tmp_path, monkeypatch):
    modules = Mock(spec=modules_runtime.ProjectModulesRuntime, last_error="injected module failure")
    modules.load_project.return_value = False
    modules.records.return_value = []
    modules.close.return_value = True
    monkeypatch.setattr(modules_runtime, "get_project_modules_runtime", lambda scene_manager: modules)

    with pytest.raises(ProjectRuntimeSupportError, match="injected module failure"):
        load_project_modules(tmp_path, log_prefix="[test]")

    modules.load_project.assert_called_once_with(tmp_path)
    modules.close.assert_called_once_with()


def test_player_cli_runs_headless_empty_scene(tmp_path):
    _write_scene(tmp_path, {"entities": []})
    result = subprocess.run(
        [sys.executable, "-m", "termin.player", tmp_path, "--scene", "Main.scene", "--headless",
         "--frames", "2", "--dt", "0.01", "--no-assets", "--no-modules"],
        text=True, capture_output=True, timeout=60,
    )
    assert result.returncode == 0, result.stdout + result.stderr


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

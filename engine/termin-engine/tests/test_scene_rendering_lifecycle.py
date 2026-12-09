import pytest
import termin.bootstrap

from termin.engine import (
    deserialize_scene as engine_deserialize_scene,
    scene_ext_attached_names,
)
from termin.render import TcSceneLighting, scene_render_state


@pytest.fixture(autouse=True)
def _bootstrap_runtime():
    termin.bootstrap.bootstrap_player()
    yield
    termin.bootstrap.shutdown_player()


def test_engine_deserialize_scene_registers_defaults_and_migrates_legacy_render_state():
    scene = engine_deserialize_scene(
        {
            "uuid": "legacy-render-scene",
            "background_color": [0.25, 0.5, 0.75, 1.0],
            "ambient_color": [0.1, 0.2, 0.3],
            "ambient_intensity": 2.0,
            "entities": [],
        },
        "legacy-render-smoke",
    )
    try:
        render_state = scene_render_state(scene)
        lighting = render_state.lighting()

        assert scene.uuid == "legacy-render-scene"
        assert scene_ext_attached_names(scene) == [
            "render_mount",
            "render_state",
            "collision_world",
        ]
        background = render_state.get_background_srgb_color()
        assert (round(background.r, 3), round(background.g, 3), round(background.b, 3), round(background.a, 3)) == (
            0.25, 0.5, 0.75, 1.0)
        ambient = render_state.ambient_srgb_color
        assert (round(ambient.r, 3), round(ambient.g, 3), round(ambient.b, 3)) == (0.1, 0.2, 0.3)
        assert round(render_state.ambient_intensity, 3) == 2.0
        assert isinstance(lighting, TcSceneLighting)
        assert lighting.valid()
        lighting_ambient = lighting.ambient_srgb_color
        assert (round(lighting_ambient.r, 3), round(lighting_ambient.g, 3), round(lighting_ambient.b, 3)) == (
            0.1, 0.2, 0.3)
    finally:
        scene.destroy()


def test_scene_local_render_request_is_consumed_by_scene_manager_tick():
    from termin.engine import SceneManager, scene as engine_scene

    manager = SceneManager()
    key = engine_scene.SceneKey("render-invalidated", engine_scene.SceneRole.RUNTIME)
    scene = manager.create_scene(key)
    manager.set_mode(key, engine_scene.SceneMode.STOP)

    assert manager.tick(0.0)
    assert not manager.tick(0.0)
    scene.request_render()
    assert manager.tick(0.0)
    assert not manager.tick(0.0)


def test_file_load_defers_editor_start_until_authoring_activation(tmp_path):
    from termin.engine import SceneKey, SceneManager, SceneRole
    from termin.scene import PythonComponent, SceneMode, publish_python_component

    calls = []

    class EditorLoadProbe(PythonComponent):
        def on_editor_start(self):
            calls.append(self.scene.get_mode())

    publish_python_component(EditorLoadProbe, owner="scene-file-test")
    manager = SceneManager()
    try:
        source_key = SceneKey("source", SceneRole.AUTHORING)
        source = manager.create_scene(source_key)
        source.create_entity("item").add_component(EditorLoadProbe())
        path = str(tmp_path / "example.scene")
        assert manager.save_scene(source_key, path)
        for role in (SceneRole.RUNTIME, SceneRole.AUTHORING):
            scene = manager.load_scene(SceneKey("copy", role), path)
            assert scene.find_entity_by_name("item").get_component(EditorLoadProbe) is not None
            assert not scene.is_active and calls == []
            scene.set_mode(SceneMode.STOP)
            scene.set_mode(SceneMode.INACTIVE)
            scene.set_mode(SceneMode.STOP)
            assert calls == ([SceneMode.STOP] if role == SceneRole.AUTHORING else [])
    finally:
        manager.close_all_scenes()


def test_saving_inactive_scene_reports_write_errors_and_keeps_last_path(tmp_path):
    from termin.engine import SceneKey, SceneManager, SceneRole

    manager = SceneManager()
    key = SceneKey("generated", SceneRole.AUTHORING)
    scene = manager.create_scene(key)
    try:
        path = str(tmp_path / "Generated.scene")
        assert manager.save_scene(key, path)
        assert not manager.save_scene(key, str(tmp_path / "missing" / "Generated.scene"))
        assert manager.get_scene_path(key) == path
        assert not scene.is_active
    finally:
        manager.close_all_scenes()


def test_scene_local_invalidation_preserves_host_wide_and_play_rendering():
    from termin.engine import SceneManager, scene as engine_scene

    manager = SceneManager()
    key = engine_scene.SceneKey("render-modes", engine_scene.SceneRole.RUNTIME)
    manager.create_scene(key)
    manager.set_mode(key, engine_scene.SceneMode.STOP)

    manager.request_render()
    assert manager.tick(0.0)
    assert not manager.tick(0.0)

    manager.set_mode(key, engine_scene.SceneMode.PLAY)
    assert manager.tick(0.0)
    assert manager.tick(0.0)


def test_scene_manager_callbacks_accept_none_for_shutdown_cleanup():
    from termin.engine import SceneManager

    manager = SceneManager()
    manager.set_on_after_render(lambda: None)
    manager.set_on_after_render(None)
    manager.set_on_before_scene_close(lambda _scene: None)
    manager.set_on_before_scene_close(None)


def test_scene_manager_invokes_before_close_hook_before_releasing_scene():
    from termin.engine import SceneManager, scene as engine_scene

    manager = SceneManager()
    closed: list[object] = []
    manager.set_on_before_scene_close(closed.append)
    key = engine_scene.SceneKey("before-close-hook", engine_scene.SceneRole.RUNTIME)
    manager.create_scene(key)
    manager.close_scene(key)

    assert closed == [key]

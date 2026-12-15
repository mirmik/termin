import json
import subprocess
import sys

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


def test_assigning_shadow_settings_initializes_render_state_on_a_new_scene():
    from termin.lighting import ShadowSettings
    from termin.scene import TcScene

    scene = TcScene.create("shadow-settings")
    try:
        state = scene_render_state(scene)
        state.shadow_settings = ShadowSettings(ShadowSettings.METHOD_POISSON, 1.5, 0.02)

        assert "render_state" in scene_ext_attached_names(scene)
        settings = state.shadow_settings
        assert settings.method == ShadowSettings.METHOD_POISSON
        assert settings.softness == pytest.approx(1.5)
        assert settings.bias == pytest.approx(0.02)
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


def test_missing_components_survive_scene_save_reopen_and_upgrade(tmp_path):
    from termin.engine import SceneKey, SceneManager, SceneRole
    from termin.inspect import InspectField
    from termin.scene import PythonComponent, publish_python_component, upgrade_unknown_components

    def chime(count, type_name="MissingChime"):
        return {"type": type_name, "source_id": f"chime-{count}", "data": {"count": count}}

    tower = {
        "name": "Tower",
        "uuid": "tower",
        "components": [chime(1), chime(2, "MissingHourChime")],
        "children": [{"name": "Bell", "uuid": "bell", "components": [chime(3)]}],
    }

    def check_branch(data):
        assert data["components"] == tower["components"]
        assert data["children"][0]["components"] == tower["children"][0]["components"]

    manager = SceneManager()
    key = SceneKey("clock", SceneRole.AUTHORING)
    path = tmp_path / "clock.scene"
    try:
        scene = manager.create_scene(key)
        assert scene.load_from_data({"entities": [tower]}) == 2
        root = scene.get_entity("tower")
        check_branch(root.serialize())
        check_branch(root.serialize_hierarchy())
        check_branch(scene.serialize()["entities"][0])
        assert manager.save_scene(key, str(path))
        check_branch(json.loads(path.read_text(encoding="utf-8"))["scene"]["entities"][0])
        manager.close_scene(key)
        reopened = manager.load_scene(key, str(path))
        check_branch(reopened.serialize()["entities"][0])

        class MissingChime(PythonComponent):
            inspect_fields = {"count": InspectField(path="count", kind="int")}

            def __init__(self):
                super().__init__()
                self.count = 0

        class MissingHourChime(MissingChime):
            pass

        publish_python_component(MissingChime, owner="scene-file-test")
        publish_python_component(MissingHourChime, owner="scene-file-test")
        assert upgrade_unknown_components(reopened, ["MissingChime", "MissingHourChime"]).upgraded == 3
        for uuid, counts in (("tower", [1, 2]), ("bell", [3])):
            components = reopened.get_entity(uuid).components
            assert [(c.count, c.source_id) for c in components] == [(n, f"chime-{n}") for n in counts]
    finally:
        manager.close_all_scenes()


def test_scene_archive_keeps_signed_integers_in_metadata_and_component_data(tmp_path):
    from termin.engine import SceneKey, SceneManager, SceneRole

    values = [-(2**63), 2**53 + 1, 2**63 - 1, 0, 0.125, True]
    data = {"samples": values}
    component = {"type": "MissingRecorder", "source_id": "recorder", "data": data}
    entity = {"name": "Tower", "uuid": "tower", "components": [component]}

    def check(samples):
        assert samples == values
        assert [type(x) for x in samples] == [int, int, int, int, float, bool]

    def check_scene(archive):
        check(archive["metadata"]["samples"])
        check(archive["entities"][0]["components"][0]["data"]["samples"])

    manager = SceneManager()
    key = SceneKey("recorder", SceneRole.AUTHORING)
    path = tmp_path / "recorder.scene"
    try:
        scene = manager.create_scene(key)
        assert scene.load_from_data({"entities": [entity], "metadata": data}) == 1
        check(scene.get_metadata()["samples"])
        check(scene.get_metadata_value("samples"))
        check_scene(scene.serialize())
        assert manager.save_scene(key, str(path))
        check_scene(json.loads(path.read_text(encoding="utf-8"))["scene"])
        manager.close_scene(key)
        check_scene(manager.load_scene(key, str(path)).serialize())
    finally:
        manager.close_all_scenes()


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


@pytest.mark.parametrize(("document", "uuid"), [
    ({"scene": {"uuid": "69f85d25-7b01-53d1-b7af-17cf8c74f0f8"}}, "69f85d25-7b01-53d1-b7af-17cf8c74f0f8"),
    ({"scenes": [{"uuid": "legacy-scene"}]}, "legacy-scene"),
    ({"scene": {}}, ""),
    ({"scene": {"uuid": ""}}, ""),
])
def test_scene_uuid_survives_file_load_and_save(tmp_path, document, uuid):
    from termin.engine import SceneKey, SceneManager, SceneRole

    path = tmp_path / "Generated.scene"
    path.write_text(json.dumps(document), encoding="utf-8")
    manager = SceneManager()
    key = SceneKey("Generated", SceneRole.AUTHORING)
    try:
        assert manager.load_scene(key, str(path)).uuid == uuid
        assert manager.save_scene(key, str(path))
        assert json.loads(path.read_text(encoding="utf-8"))["scene"]["uuid"] == uuid
    finally:
        manager.close_all_scenes()


@pytest.mark.parametrize("uuid", [42, "first\0second"])
def test_file_load_rejects_invalid_uuid_before_registering_scene(tmp_path, uuid):
    from termin.engine import SceneKey, SceneManager, SceneRole

    path = tmp_path / "Invalid.scene"
    path.write_text(json.dumps({"scene": {"uuid": uuid}}), encoding="utf-8")
    manager = SceneManager()
    key = SceneKey("Invalid", SceneRole.AUTHORING)
    with pytest.raises(ValueError, match="Scene UUID"):
        manager.load_scene(key, str(path))
    assert not manager.has_scene(key)


@pytest.mark.parametrize("layout", ["scene", "scenes[0]", "root"])
def test_file_load_rejects_duplicate_entity_uuid_before_registering_scene(tmp_path, layout):
    from termin.engine import SceneKey, SceneManager, SceneRole
    from termin.scene.scene_file import DuplicateEntityUuidError

    child = {"uuid": "same-id", "name": "Deck"}
    graph = {"entities": [
        {"uuid": "same-id", "name": "Section"},
        {"uuid": "other-id", "name": "Section", "children": [child]},
    ]}
    documents = {"scene": {"scene": graph}, "scenes[0]": {"scenes": [graph]}, "root": graph}
    path = tmp_path / "Bridge.scene"
    path.write_text(json.dumps(documents[layout]), encoding="utf-8")
    manager = SceneManager()
    key = SceneKey("Bridge", SceneRole.AUTHORING)
    try:
        with pytest.raises(DuplicateEntityUuidError) as rejected:
            manager.load_scene(key, str(path))
        assert rejected.value.uuid == "same-id"
        assert rejected.value.first_path == f"{layout}.entities[0]"
        assert rejected.value.entity_path == f"{layout}.entities[1].children[0]"
        assert not manager.has_scene(key)

        child["uuid"] = "deck-id"
        path.write_text(json.dumps(documents[layout]), encoding="utf-8")
        scene = manager.load_scene(key, str(path))
        assert scene.entity_count() == 3
        assert scene.get_entity("same-id").name == scene.get_entity("other-id").name == "Section"
        assert scene.get_entity("deck-id").transform.parent.entity.uuid == "other-id"
    finally:
        manager.close_all_scenes()


@pytest.mark.parametrize("contents", [
    "",
    "{",
    "[]",
    '{"version": "1.0", "uuid": "orphan-uuid"}',
    '{"scene": []}',
    '{"scenes": [null]}',
    '{"entities": {}}',
])
def test_invalid_scene_file_leaves_key_available_and_source_intact(tmp_path, contents):
    from termin.engine import SceneKey, SceneManager, SceneRole

    path = tmp_path / "Invalid.scene"
    original = contents.encode("utf-8")
    path.write_bytes(original)
    manager = SceneManager()
    key = SceneKey("Generated", SceneRole.AUTHORING)
    with pytest.raises(ValueError) as error:
        manager.load_scene(key, str(path))

    assert str(path) in str(error.value)
    assert not manager.has_scene(key)
    assert not manager.save_scene(key, str(path))
    assert path.read_bytes() == original
    assert manager.create_scene(key) is not None
    assert manager.close_scene(key)


def test_checked_inspect_write_reports_native_setter_failures():
    from termin.engine import SceneKey, SceneManager, SceneRole

    manager = SceneManager()
    key = SceneKey("inspect", SceneRole.AUTHORING)
    scene = manager.create_scene(key)
    try:
        component = scene.create_entity("Physics").add_component_by_name("PhysicsWorldComponent")
        assert component.to_python() is None
        component.set_field_checked("iterations", 12)
        assert component.require_field("iterations") == 12

        with pytest.raises(ValueError, match="iterations_typo.*PhysicsWorldComponent.*unknown inspect field"):
            component.set_field_checked("iterations_typo", 13)
        with pytest.raises(ValueError, match="iterations.*PhysicsWorldComponent.*rejected"):
            component.set_field_checked("iterations", {"invalid": 13})
        assert component.require_field("iterations") == 12

        text = scene.create_entity("Label").add_component_by_name("WorldTextComponent")
        text.set_field_checked("text", "Probe")
        with pytest.raises(ValueError, match="text.*WorldTextComponent.*kind 'string'"):
            text.set_field_checked("text", 42)
        assert text.require_field("text") == "Probe"
        with pytest.raises(ValueError, match="local_offset.*WorldTextComponent.*kind 'vec3'"):
            text.set_field_checked("local_offset", [1.0, "invalid", 3.0])
    finally:
        assert manager.close_scene(key)


def test_checked_inspect_write_resolves_entity_in_the_component_scene():
    from termin.engine import SceneKey, SceneManager, SceneRole

    manager = SceneManager()
    key = SceneKey("inspect", SceneRole.AUTHORING)
    scene = manager.create_scene(key)
    try:
        owner = scene.create_entity("Owner")
        root = scene.create_entity("Skeleton root")
        component = owner.add_component_by_name("SkeletonController")
        controller = component.to_python()
        component.set_field_checked("skeleton_root", root)
        assert controller.skeleton_root == root
        with pytest.raises(ValueError, match="skeleton_root.*SkeletonController.*kind 'entity'"):
            component.set_field_checked("skeleton_root", {"uuid": "missing"})
        assert controller.skeleton_root == root
        component.set_field_checked("skeleton_root", {})
        assert controller.skeleton_root is None
        component.set_field_checked("skeleton_root", {"uuid": root.uuid}, scene=scene)
        assert controller.skeleton_root == root
    finally:
        assert manager.close_scene(key)


def test_world_text_color_survives_scene_file_round_trip(tmp_path):
    from termin.engine import SceneKey, SceneManager, SceneRole
    from termin.geombase import SrgbColor
    from termin.render_components import WorldTextComponent

    source = tmp_path / "WorldText.scene"
    manager = SceneManager()
    key = SceneKey("world-text", SceneRole.AUTHORING)
    scene = manager.create_scene(key)
    try:
        label = scene.create_entity("Label")
        color = SrgbColor(0.2, 0.6, 0.8, 0.4)
        component = label.add_component(WorldTextComponent(text="Probe", color=color))
        assert component.require_field("color") == pytest.approx(color.tolist())
        with pytest.raises(ValueError, match="color.*WorldTextComponent.*kind 'color'"):
            component.set_field_checked("color", [0.2, "invalid", 0.8, 0.4])
        assert component.require_field("color") == pytest.approx(color.tolist())
        assert manager.save_scene(key, str(source))
    finally:
        assert manager.close_scene(key)

    document = json.loads(source.read_text(encoding="utf-8"))
    data = document["scene"]["entities"][0]["components"][0]["data"]
    assert data["color"] == pytest.approx([0.2, 0.6, 0.8, 0.4])
    legacy = tmp_path / "LegacyWorldText.scene"
    del data["color"]
    legacy.write_text(json.dumps(document), encoding="utf-8")

    result = subprocess.run(
        [sys.executable, "-I", "-c", """
import sys

from termin.bootstrap import bootstrap_player
from termin.engine import SceneKey, SceneManager, SceneRole

bootstrap_player()
manager = SceneManager()
for index, expected in enumerate([(0.2, 0.6, 0.8, 0.4), (1.0, 1.0, 1.0, 1.0)]):
    key = SceneKey(str(index), SceneRole.AUTHORING)
    scene = manager.load_scene(key, sys.argv[index + 1])
    component = scene.find_entity_by_name("Label").get_tc_component("WorldTextComponent")
    color = component.to_python().color
    assert all(abs(a - b) < 1e-6 for a, b in zip((color.r, color.g, color.b, color.a), expected))
    assert manager.close_scene(key)
""", str(source), str(legacy)],
        capture_output=True, text=True, timeout=30, check=False,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    assert "Kind 'color' not registered" not in result.stdout + result.stderr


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


@pytest.mark.parametrize("editor", [False, True])
def test_tick_allows_the_current_scene_to_leave_the_registry(editor):
    from termin.engine import SceneKey, SceneManager, SceneRole
    from termin.scene import PythonComponent, SceneMode, publish_python_component

    manager = SceneManager()
    key = SceneKey("departing", SceneRole.AUTHORING if editor else SceneRole.RUNTIME)
    changes = []

    class Departing(PythonComponent):
        def update(self, dt):
            changes.append(manager.unregister_scene(key))

    publish_python_component(Departing, owner="scene-registry-test")
    room = manager.create_scene(key)
    try:
        actor = Departing()
        actor.active_in_editor = True
        room.create_entity("Actor").add_component(actor)
        manager.set_mode(key, SceneMode.STOP if editor else SceneMode.PLAY)
        manager.tick(0.0)
        manager.tick(0.0)
        assert changes == [True]
        assert room.is_alive() and not manager.is_registered(room)
    finally:
        manager.close_all_scenes()
        if room.is_alive():
            room.destroy()


def test_tick_updates_a_replacement_scene_only_on_the_next_pass():
    from termin.engine import SceneKey, SceneManager, SceneRole
    from termin.scene import PythonComponent, SceneMode, publish_python_component

    manager = SceneManager()
    keys = [SceneKey(name, SceneRole.RUNTIME) for name in ("left", "right")]
    visits = []

    class MovingRoom(PythonComponent):
        def update(self, dt):
            visits.append(self.entity.name)
            if len(visits) == 1:
                other = keys[1] if visits[0] == "left" else keys[0]
                manager.close_scene(other)
                open_room(other, "replacement")

    def open_room(key, name):
        room = manager.create_scene(key)
        room.create_entity(name).add_component(MovingRoom())
        manager.set_mode(key, SceneMode.PLAY)

    publish_python_component(MovingRoom, owner="scene-registry-test")
    try:
        for key in keys:
            open_room(key, key.identity)
        manager.tick(0.0)
        assert len(visits) == 1
        manager.tick(0.0)
        assert sorted(visits[1:]) == sorted([visits[0], "replacement"])
    finally:
        manager.close_all_scenes()


def test_before_close_failure_releases_the_key_for_another_attempt():
    from termin.engine import SceneKey, SceneManager, SceneRole

    manager = SceneManager()
    key = SceneKey("retry", SceneRole.RUNTIME)
    scene = manager.create_scene(key)

    def fail(_key):
        raise RuntimeError("close interrupted")

    manager.set_on_before_scene_close(fail)
    try:
        with pytest.raises(RuntimeError, match="close interrupted"):
            manager.close_scene(key)
    finally:
        manager.set_on_before_scene_close(None)
    assert manager.is_registered(scene)
    assert manager.close_scene(key)
    assert not scene.is_alive()


def test_engine_shutdown_does_not_leave_replacements_registered():
    from termin.engine import EngineCore, SceneKey, SceneRole

    engine = EngineCore()
    manager = engine.scene_manager
    key = SceneKey("original", SceneRole.RUNTIME)
    other = SceneKey("replacement", SceneRole.RUNTIME)
    created = []
    scene = manager.create_scene(key)
    manager.set_on_before_scene_close(lambda _key: created.append(manager.create_scene(other)))
    try:
        assert engine.shutdown()
    finally:
        manager.set_on_before_scene_close(None)
    assert created == [None]
    assert not scene.is_alive()
    assert manager.scene_entries() == []


def test_scene_close_right_follows_registration_across_managers():
    from termin.engine import SceneKey, SceneManager, SceneRole

    first, second = SceneManager(), SceneManager()
    key = SceneKey("transfer", SceneRole.RUNTIME)
    scene = first.create_scene(key)
    handle = scene.scene_handle()
    try:
        assert not second.register_scene(key, handle)
        assert not second.has_scene(key)
        borrowed = first.get_scene(key)
        borrowed.destroy()
        assert borrowed.is_alive() and scene.is_alive()
        assert first.unregister_scene(key)
        assert first.get_scene(key) is None
        assert second.register_scene(key, handle)
        assert second.close_scene(key)
        assert not scene.is_alive() and not borrowed.is_alive()
        assert not first.register_scene(key, handle)
    finally:
        first.close_all_scenes()
        second.close_all_scenes()
        if scene.is_alive():
            scene.destroy()

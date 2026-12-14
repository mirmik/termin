import json

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.engine import EngineCore, SceneKey, SceneRole, world_context
from termin.player.runtime import PlayerRuntime, populate_runtime_scene, read_runtime_scene_document
from termin.scene import SceneMode, TcScene


@pytest.fixture
def room(tmp_path):
    path = tmp_path / "Room.scene"
    graph = {"uuid": "room-42", "entities": [{"name": "Lamp", "uuid": "lamp-24"}]}
    path.write_text(json.dumps({"scene": graph}), encoding="utf-8")
    return path


@pytest.fixture
def player(room):
    bootstrap_player()
    engine = EngineCore()
    try:
        assert engine.begin_session()
        yield PlayerRuntime(room.parent, room.name, engine=engine)
    finally:
        engine.scene_manager.set_on_before_scene_close(None)
        if engine.has_runtime_session:
            engine.end_session()
        engine.shutdown()
        shutdown_player()


@pytest.mark.parametrize("identity", ["../Room.scene", "./Room.scene", "Invalid.scene", "Missing.scene"])
def test_document_errors_precede_manager_access(room, identity):
    (room.parent / "Invalid.scene").write_text('{"scene":{"entities":false}}', encoding="utf-8")
    player = PlayerRuntime(room.parent, identity, engine=object())
    with pytest.raises((OSError, ValueError)):
        read_runtime_scene_document(room.parent, identity)
    assert player._materialize_runtime_scene(identity, bind=True) is None
    assert not player._owned_runtime_identities


def test_populate_standalone_scene_leaves_registration_and_binding_to_owner(player, room):
    engine = player._engine
    manager = engine.scene_manager
    live_key = SceneKey("Current.scene", SceneRole.RUNTIME)
    live = manager.create_scene(live_key)
    assert engine.bind_runtime_scene(live)
    manager.set_mode(live_key, SceneMode.PLAY)
    context = world_context(live)
    key = SceneKey(room.name, SceneRole.RUNTIME)
    document = read_runtime_scene_document(room.parent, room.name)
    room.unlink()  # Population uses the checked graph, without reopening the scene file.
    scene = TcScene.create(room.name)
    try:
        populate_runtime_scene(scene, document)
        assert scene.uuid == "room-42"
        assert scene.source_path == str(room)
        assert scene.find_entity_by_name("Lamp").uuid == "lamp-24"
        assert scene.get_mode() == SceneMode.INACTIVE
        assert not manager.is_registered(scene)
        assert not manager.has_scene(key)
        assert not world_context(scene).valid
        assert not player._owned_runtime_identities
        assert live.get_mode() == SceneMode.PLAY
        assert context.valid and world_context(live) == context

        assert manager.register_scene(key, scene.scene_handle())
        assert manager.get_scene(key).uuid == "room-42"
        assert not world_context(scene).valid
        assert manager.close_scene(scene)
        assert not scene.is_alive()
    finally:
        if scene.is_alive() and not manager.is_registered(scene):
            scene.destroy()


def test_populate_rejects_active_or_destroyed_scene_before_mutation(player, room):
    document = read_runtime_scene_document(room.parent, room.name)
    scene = TcScene.create("Current")
    try:
        scene.uuid = "keep"
        scene.set_mode(SceneMode.STOP)
        with pytest.raises(ValueError, match="INACTIVE"):
            populate_runtime_scene(scene, document)
        assert scene.uuid == "keep"
        assert scene.entity_count() == 0
    finally:
        scene.destroy()
    with pytest.raises(ValueError, match="alive"):
        populate_runtime_scene(scene, document)


@pytest.mark.parametrize("bind", [True, False])
def test_sync_load_registers_before_population_and_only_binds_startup(player, room, bind, monkeypatch):
    from termin.glb_adapters import scene_animation_repair
    from termin.player import bake_lighting
    from termin.project_modules import runtime as project_modules

    manager = player._engine.scene_manager
    key = SceneKey(room.name, SceneRole.RUNTIME)
    events = []

    def repair(data):
        scene = manager.get_scene(key)
        events.append(("repair", world_context(scene).valid, scene.entity_count()))
        data["entities"][0]["name"] = "Repaired"

    def upgrade(scene):
        events.append(("upgrade", scene.find_entity_by_name("Repaired").uuid))
        return 1

    def light(scene, path):
        events.append(("light", scene.uuid, path, set(player._owned_runtime_identities)))
        return False

    monkeypatch.setattr(scene_animation_repair, "repair_glb_animation_player_clip_refs", repair)
    monkeypatch.setattr(project_modules, "upgrade_scene_unknown_components", upgrade)
    monkeypatch.setattr(bake_lighting, "apply_baked_lighting", light)
    scene = player._materialize_runtime_scene(room.name, bind=bind)
    assert scene is not None
    assert events == [("repair", bind, 0), ("upgrade", "lamp-24"), ("light", "room-42", room, set())]
    assert manager.key_of(scene) == key
    assert scene.get_mode() == SceneMode.INACTIVE
    assert world_context(scene).valid == bind
    assert player._owned_runtime_identities == {room.name}


def test_late_failure_leaves_partial_scene_for_owner_and_sync_owner_closes_once(player, room, monkeypatch):
    from termin.player import bake_lighting

    manager = player._engine.scene_manager
    key = SceneKey(room.name, SceneRole.RUNTIME)
    closed = []
    loaded = []

    def fail(scene, path):
        loaded.append(scene)
        raise RuntimeError("lighting failed")

    def before_close(closing_key):
        closed.append((closing_key, world_context(loaded[-1]).valid))

    monkeypatch.setattr(bake_lighting, "apply_baked_lighting", fail)
    manager.set_on_before_scene_close(before_close)
    standalone = TcScene.create(room.name)
    try:
        with pytest.raises(RuntimeError, match="lighting failed"):
            populate_runtime_scene(standalone, read_runtime_scene_document(room.parent, room.name))
        assert standalone.is_alive() and standalone.entity_count() == 1
        assert not manager.is_registered(standalone)
        assert not closed
    finally:
        standalone.destroy()

    assert player._materialize_runtime_scene(room.name, bind=True) is None
    assert closed == [(key, False)]
    assert not loaded[-1].is_alive()
    assert not manager.has_scene(key)
    assert not player._owned_runtime_identities


def test_refused_binding_closes_empty_scene_once(player, room):
    manager = player._engine.scene_manager
    assert player._engine.end_session()
    closed = []
    manager.set_on_before_scene_close(lambda key: closed.append((key, manager.get_scene(key).entity_count())))
    key = SceneKey(room.name, SceneRole.RUNTIME)
    assert player._materialize_runtime_scene(room.name, bind=True) is None
    assert closed == [(key, 0)]
    assert not manager.has_scene(key)
    assert not player._owned_runtime_identities

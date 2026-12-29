import json
from threading import Event, get_ident
from time import monotonic, sleep

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.engine import (
    EngineCore, ResourceSet, SceneKey, SceneLoadState, SceneResourcePolicy, SceneRole, SceneTransitionState,
    collect_scene_resources, world_context,
)
from termin.project_modules import runtime_scene
from termin.project_modules.runtime_scene import populate_runtime_scene, read_runtime_scene_document
from termin.scene import SceneMode, TcScene
from termin.scene.scene_document import new_derived_document, read_scene_document, write_scene_document
from termin.scene.scene_overrides import FieldAddress, SceneOverrides


ROOM = SceneKey("Room.scene", SceneRole.RUNTIME)


@pytest.fixture
def room(tmp_path):
    path = tmp_path / ROOM.identity
    graph = {"uuid": "room-42", "entities": [{"name": "Lamp", "uuid": "lamp-24"}]}
    path.write_text(json.dumps({"scene": graph}), encoding="utf-8")
    return path


@pytest.fixture
def night(room):
    base = read_scene_document(room)
    lamp, = base.scene["entities"]
    lamp["components"] = [{"type": "LightComponent", "source_id": "light", "data": {"intensity": 10.}}]
    base.scene["entities"].append({"uuid": "door", "name": "Door"})
    room.write_text(json.dumps(base.data), encoding="utf-8")
    changes = SceneOverrides("Night").set(FieldAddress("door", None, "suppressed"), True)
    changes = changes.set(FieldAddress("lamp-24", None, "transform.position"), [1, 2, 3])
    changes = changes.set(FieldAddress("lamp-24", "LightComponent", "intensity"), 50., source_id="light", kind="double")
    document = new_derived_document(room.parent, "Night.scene", base).with_overrides(changes.local)
    write_scene_document(document)
    return document


@pytest.fixture
def core():
    bootstrap_player()
    engine = EngineCore()
    try:
        yield engine
    finally:
        engine.scene_manager.set_on_before_scene_close(None)
        if engine.has_runtime_session:
            engine.end_session()
        engine.shutdown()
        shutdown_player()


def _project_session(core, root, *, background=False):
    assert core.begin_session()
    runtime_scene.install_project_scene_provider(core, root, background=background)
    return core


@pytest.fixture
def engine(core, tmp_path):
    return _project_session(core, tmp_path)


@pytest.fixture
def closed(core):
    keys = []
    core.scene_manager.set_on_before_scene_close(keys.append)
    return keys


def test_document_errors_leave_no_registered_scene(engine, room, closed):
    (room.parent / "Invalid.scene").write_text('{"scene":{"entities":false}}', encoding="utf-8")
    # Each rejected startup must leave the session ready for the next request.
    for identity, error, detail in (
        ("../Room.scene", ValueError, "outside project root"),
        ("./Room.scene", ValueError, "resolves as"),
        ("Invalid.scene", ValueError, "entities must be an array"),
        ("Missing.scene", FileNotFoundError, "Missing.scene"),
    ):
        with pytest.raises(error, match=detail):
            read_runtime_scene_document(room.parent, identity)
        assert engine.load_initial_scene(identity) is None
        assert not engine.scene_manager.scene_entries()
        assert not engine.runtime_scenes()
        assert not closed
    assert engine.load_initial_scene(room.name).uuid == "room-42"


def _bind_external(engine, name):
    key = SceneKey(name, SceneRole.RUNTIME)
    scene = engine.scene_manager.create_scene(key)
    assert engine.bind_runtime_scene(scene)
    return scene


def test_populate_standalone_scene_leaves_registration_and_binding_to_owner(engine, room):
    manager = engine.scene_manager
    live = _bind_external(engine, "Current.scene")
    manager.set_mode(manager.key_of(live), SceneMode.PLAY)
    context = world_context(live)
    document = read_runtime_scene_document(room.parent, room.name)
    room.unlink()  # Population uses the checked graph, without reopening the scene file.
    scene = TcScene.create(room.name)
    try:
        scene.uuid = "keep"
        scene.set_mode(SceneMode.STOP)
        with pytest.raises(ValueError, match="INACTIVE"):
            populate_runtime_scene(scene, document)
        assert scene.uuid == "keep" and scene.entity_count() == 0

        scene.set_mode(SceneMode.INACTIVE)
        populate_runtime_scene(scene, document)
        assert scene.uuid == "room-42"
        assert scene.source_path == str(room)
        assert scene.find_entity_by_name("Lamp").uuid == "lamp-24"
        assert scene.get_mode() == SceneMode.INACTIVE
        assert not manager.is_registered(scene)
        assert not manager.has_scene(ROOM)
        assert not world_context(scene).valid
        assert not engine.runtime_scenes()
        assert live.get_mode() == SceneMode.PLAY
        assert context.valid and world_context(live) == context

        assert manager.register_scene(ROOM, scene.scene_handle())
        assert manager.get_scene(ROOM).uuid == "room-42"
        assert not world_context(scene).valid
        assert manager.close_scene(scene)
        assert not scene.is_alive()
    finally:
        if scene.is_alive() and not manager.is_registered(scene):
            scene.destroy()
    with pytest.raises(ValueError, match="alive"):
        populate_runtime_scene(scene, document)


@pytest.mark.parametrize("startup", [True, False])
def test_provider_registers_only_after_population_and_exposes_startup_context(engine, room, startup, monkeypatch):
    from termin.glb_adapters import scene_animation_repair
    from termin.project_modules import runtime as project_modules

    manager = engine.scene_manager
    events = []

    def repair(data):
        events.append(("repair", manager.has_scene(ROOM)))
        data["entities"][0]["name"] = "Repaired"

    def upgrade(scene):
        events.append(("upgrade", scene.find_entity_by_name("Repaired").uuid, world_context(scene).valid))
        return 1

    def light(scene, path):
        events.append(("light", scene.uuid, path, manager.is_registered(scene), engine.runtime_scenes()))
        return False

    monkeypatch.setattr(scene_animation_repair, "repair_glb_animation_player_clip_refs", repair)
    monkeypatch.setattr(project_modules, "upgrade_scene_unknown_components", upgrade)
    monkeypatch.setattr(runtime_scene, "apply_baked_lighting", light)
    if startup:
        scene = engine.load_initial_scene(room.name)
    else:
        context = world_context(_bind_external(engine, "Current.scene"))
        assert context.preload_scene(room.name)
        assert not manager.has_scene(ROOM)
        engine.tick(0.0)
        scene = manager.get_scene(ROOM)
        assert context.primary_scene is None
    assert scene is not None
    assert events == [
        ("repair", False),
        ("upgrade", "lamp-24", startup),
        ("light", "room-42", room, False, []),
    ]
    assert manager.key_of(scene) == ROOM
    assert manager.get_scene_path(ROOM) == str(room)
    assert scene.get_mode() == SceneMode.INACTIVE
    assert world_context(scene).valid
    assert [manager.key_of(item) for item in engine.runtime_scenes()] == [ROOM]


def test_late_failure_destroys_only_provider_scene_without_registration_and_allows_retry(engine, room, closed, monkeypatch):
    manager = engine.scene_manager
    loaded = []

    def fail(scene, path):
        loaded.append(scene)
        raise RuntimeError("lighting failed")

    monkeypatch.setattr(runtime_scene, "apply_baked_lighting", fail)
    standalone = TcScene.create(room.name)
    try:
        with pytest.raises(RuntimeError, match="lighting failed"):
            populate_runtime_scene(standalone, read_runtime_scene_document(room.parent, room.name))
        assert standalone.is_alive() and standalone.entity_count() == 1
        assert not manager.is_registered(standalone)
        assert not closed
    finally:
        standalone.destroy()

    assert engine.load_initial_scene(room.name) is None
    assert not closed
    assert len(loaded) == 2 and not loaded[1].is_alive()
    assert not manager.has_scene(ROOM)
    assert not engine.runtime_scenes()

    monkeypatch.setattr(runtime_scene, "apply_baked_lighting", lambda scene, path: False)
    retry = engine.load_initial_scene(room.name)
    assert retry is not None and world_context(retry).valid
    assert retry.find_entity_by_name("Lamp").uuid == "lamp-24"
    assert engine.end_session()
    assert closed == [ROOM]
    assert not retry.is_alive()


def test_session_ends_only_its_own_scenes_and_preserves_external_bindings_for_their_owner(engine, room, closed):
    manager = engine.scene_manager
    owned = engine.load_initial_scene(room.name)
    assert owned is not None
    external = _bind_external(engine, "Borrowed.scene")
    authoring = manager.create_scene(SceneKey(room.name, SceneRole.AUTHORING))
    assert [manager.key_of(scene) for scene in engine.runtime_scenes()] == [ROOM]

    assert engine.end_session()
    assert closed == [ROOM]
    assert not owned.is_alive()
    assert external.is_alive() and manager.is_registered(external)
    assert not world_context(external).valid
    assert authoring.is_alive() and manager.is_registered(authoring)

    # Outside a session even a valid provider cannot publish a scene.
    assert engine.load_initial_scene(room.name, lambda *args: None) is None
    assert not manager.has_scene(ROOM) and not engine.runtime_scenes()
    assert closed == [ROOM]


def _finish_request(engine, world):
    deadline = monotonic() + 10
    while (status := world.scene_load_status).pending:
        if monotonic() >= deadline:
            pytest.fail(f"Scene request {status.id} timed out in {status.state}")
        engine.tick(0.0)
        sleep(0.001)
    return status


def _active_menu(engine, **options):
    menu = engine.load_initial_scene("menu", lambda *args: None)
    world = world_context(menu)
    assert world.transition_to("menu", **options)
    assert _finish_request(engine, world).transition == SceneTransitionState.SUCCEEDED
    assert world.primary_scene.equal(menu)
    return menu, world


def test_transition_keeps_base_and_layer_separate_with_shared_entity_uuids(engine, room, night):
    original = {path: path.read_bytes() for path in (room, night.path)}
    initial = engine.load_initial_scene(night.path.name)
    assert initial is not None and initial.get_mode() == SceneMode.INACTIVE
    world = world_context(initial)
    for path in (night.path, room, night.path):
        assert world.transition_to(path.name)
        assert _finish_request(engine, world).transition == SceneTransitionState.SUCCEEDED
        assert world.primary_scene.equal(engine.scene_manager.get_scene(SceneKey(path.name, SceneRole.RUNTIME)))

    assert world.primary_scene.equal(initial) and len(engine.runtime_scenes()) == 2
    for path, uuid, position, intensity in (
        (room, "room-42", [0, 0, 0], 10.),
        (night.path, night.uuid, [1, 2, 3], 50.),
    ):
        key = SceneKey(path.name, SceneRole.RUNTIME)
        scene = engine.scene_manager.get_scene(key)
        assert scene.uuid == uuid
        assert scene.source_path == engine.scene_manager.get_scene_path(key) == str(path)
        assert (scene.get_entity("door") is None) == (path == night.path)
        lamp = scene.get_entity("lamp-24")
        assert list(lamp.transform.local_pose().lin) == position
        assert lamp.get_tc_component("LightComponent").require_field("intensity") == intensity
        assert path.read_bytes() == original[path]


@pytest.mark.parametrize("reason", ["missing", "base UUID mismatch", "missing referenced entity"])
def test_invalid_layer_never_publishes_a_partial_scene(engine, room, night, reason):
    original = room.read_bytes()
    if reason == "missing":
        room.unlink()
    elif reason == "base UUID mismatch":
        room.write_text('{"scene":{"uuid":"replacement","entities":[]}}', encoding="utf-8")
    else:
        base = read_scene_document(room)
        base.scene["entities"][0]["components"].append({
            "type": "SkeletonController", "source_id": "bones", "data": {"skeleton_root": {"uuid": "door"}},
        })
        room.write_text(json.dumps(base.data), encoding="utf-8")
    assert engine.load_initial_scene(night.path.name) is None
    assert not engine.scene_manager.scene_entries() and not engine.runtime_scenes()

    current, world = _active_menu(engine)
    assert world.transition_to(night.path.name)
    status = _finish_request(engine, world)
    assert status.transition == SceneTransitionState.FAILED
    assert night.path.name in status.error and room.name in status.error
    if reason != "missing":
        assert reason in status.error
    assert world.primary_scene.equal(current) and current.get_mode() == SceneMode.PLAY
    assert world.scene_identities == ("menu",)
    assert not engine.scene_manager.has_scene(SceneKey(night.path.name, SceneRole.RUNTIME))
    room.write_bytes(original)
    assert world.transition_to(night.path.name)
    assert _finish_request(engine, world).transition == SceneTransitionState.SUCCEEDED
    assert world.primary_scene.uuid == night.uuid


def test_background_project_load_prepares_one_private_scene_and_joins_transition(core, room, monkeypatch):
    engine = _project_session(core, room.parent, background=True)
    menu, world = _active_menu(engine)
    entered, resume = Event(), Event()
    read = runtime_scene.read_runtime_scene_document
    calls = []

    def paused(root, identity):
        calls.append(identity)
        entered.set()
        if not resume.wait(10):
            raise TimeoutError("Provider was not released")
        return read(root, identity)

    monkeypatch.setattr(runtime_scene, "read_runtime_scene_document", paused)
    try:
        assert world.preload_scene(room.name)
        queued = world.scene_load_status
        assert queued.state == SceneLoadState.QUEUED
        engine.tick(0.0)
        assert entered.wait(10)
        assert world.transition_to(room.name)
        engine.tick(0.01)
        assert world.primary_scene.equal(menu)
        assert world.scene_load_status.state == SceneLoadState.LOADING
        assert world.scene_load_status.id == queued.id
        assert world.scene_identities == ("menu",)
        assert not engine.scene_manager.has_scene(ROOM)
    finally:
        resume.set()
    done = _finish_request(engine, world)
    assert done.state == SceneLoadState.READY and done.transition == SceneTransitionState.SUCCEEDED
    assert done.id == queued.id and done.explicit_preload
    assert queued.state == SceneLoadState.QUEUED
    assert calls == [room.name]
    loaded = world.primary_scene
    assert loaded.find_entity_by_name("Lamp").uuid == "lamp-24"
    assert engine.end_session()
    assert not menu.is_alive() and not loaded.is_alive()


@pytest.mark.parametrize("background", [False, True])
def test_provider_failure_retry_and_external_reuse_of_loaded_scene_key(core, room, background):
    engine = _project_session(core, room.parent, background=background)
    manager = engine.scene_manager
    menu = engine.load_initial_scene(room.name)
    world = world_context(menu)
    missing = room.parent / "Next.scene"
    key = SceneKey(missing.name, SceneRole.RUNTIME)
    assert world.preload_scene(missing.name)
    failed = _finish_request(engine, world)
    assert failed.state == SceneLoadState.FAILED and missing.name in failed.error
    assert not manager.has_scene(key)
    missing.write_text('{"scene":{"uuid":"retry","entities":[]}}')
    assert world.preload_scene(missing.name)
    done = _finish_request(engine, world)
    assert done.id != failed.id and done.state == SceneLoadState.READY
    loaded = manager.get_scene(key)
    assert loaded.uuid == "retry"
    assert manager.close_scene(loaded)
    replacement = manager.create_scene(key)
    # Both registrations now belong to the caller, even with the original handle.
    assert manager.unregister_scene(ROOM)
    assert manager.register_scene(ROOM, menu.scene_handle())
    assert not engine.runtime_scenes()
    assert engine.end_session()
    assert not loaded.is_alive()
    for scene in (menu, replacement):
        assert scene.is_alive() and manager.is_registered(scene)
        assert not world_context(scene).valid


def _wait_for_cancellation(cancelled):
    deadline = monotonic() + 10
    while not cancelled():
        if monotonic() > deadline:
            raise TimeoutError("Worker did not observe cancellation")
        sleep(0.001)


@pytest.mark.parametrize("shutdown", [False, True])
def test_end_session_wakes_python_provider_before_disposing_partial_scene(core, night, shutdown, monkeypatch):
    started = Event()
    observed = []

    def paused(scene, document, *, cancelled, **options):
        started.set()
        _wait_for_cancellation(cancelled)
        populate_runtime_scene(scene, document, cancelled=cancelled, **options)
        observed.append((scene, document, scene.is_alive(), scene.entity_count()))

    monkeypatch.setattr(runtime_scene, "populate_runtime_scene", paused)
    engine = _project_session(core, night.path.parent, background=True)
    assert not engine.set_scene_load_provider(lambda *args: None)
    world = world_context(engine.load_initial_scene("menu", lambda *args: None))
    assert world.transition_to(night.path.name)
    engine.tick(0.0)
    assert started.wait(10)
    if shutdown:
        # The final release of this callback needs the interpreter attached
        # again, even when shutdown had to wait for a Python worker.
        engine.rendering_manager.set_display_factory(lambda name: None)
        assert engine.shutdown()
    else:
        assert engine.end_session()
    assert world.scene_load_status.state == SceneLoadState.CANCELLED
    (partial, document, alive, count), = observed
    assert alive and count == 0
    assert document.path == night.path and document.data["uuid"] == night.uuid
    assert [node["uuid"] for node in document.data["entities"]] == ["lamp-24"]
    assert not partial.is_alive()
    assert not engine.scene_manager.scene_entries()


def test_simulation_skips_frame_preparation_but_accepts_explicit_resource_selection(core):
    assert core.begin_session(render=False)
    selected = []

    def choose(scene):
        selected.append(scene.name)
        return ResourceSet()

    def unexpected_plan(scene, additions):
        raise AssertionError("A simulation requested frame resources")

    assert core.set_scene_load_provider(lambda *args: None, plan_resources=unexpected_plan)
    menu, world = _active_menu(core)
    assert world.preload_scene(ROOM.identity)
    request = world.scene_load_status.id
    assert world.transition_to(ROOM.identity, resources=SceneResourcePolicy.skip())
    assert world.scene_load_status.id == request
    assert _finish_request(core, world).transition == SceneTransitionState.SUCCEEDED
    assert not core.render_topology.is_attached(world.primary_scene)
    assert world.transition_to("menu", resources=SceneResourcePolicy.custom(choose))
    assert _finish_request(core, world).transition == SceneTransitionState.SUCCEEDED
    assert selected == ["menu"]
    assert world.primary_scene.equal(menu)
    assert not core.render_topology.is_attached(menu)


@pytest.mark.parametrize("background", [False, True])
def test_provider_resource_plan_runs_only_for_automatic_requests(core, background):
    assert core.begin_session()
    owner = get_ident()
    phases = []

    def plan(scene, additions):
        assert get_ident() == owner and len(additions) == 0
        phases.append("plan")
        existing = core.scene_manager.has_scene(ROOM)

        def work(cancelled):
            assert get_ident() != owner and not cancelled()
            phases.append("work")
            if len(phases) == 2:
                raise ValueError("invalid animation")

            def publish():
                assert get_ident() == owner
                assert scene.get_mode() == SceneMode.INACTIVE
                assert core.scene_manager.has_scene(ROOM) == existing
                assert world.primary_scene.equal(menu)
                phases.append("republish" if existing else "publish")

            return publish

        return work

    assert core.set_scene_load_provider(lambda *args: None, background=background, plan_resources=plan)
    menu, world = _active_menu(core, resources=SceneResourcePolicy.skip())
    assert world.preload_scene(ROOM.identity)
    status = _finish_request(core, world)
    assert status.state == SceneLoadState.FAILED and "invalid animation" in status.error
    assert not core.scene_manager.has_scene(ROOM)
    assert world.preload_scene(ROOM.identity)
    assert _finish_request(core, world).state == SceneLoadState.READY
    assert world.preload_scene(ROOM.identity, resources=SceneResourcePolicy.custom(lambda scene: ResourceSet()))
    assert _finish_request(core, world).state == SceneLoadState.READY
    assert world.transition_to(ROOM.identity)
    assert _finish_request(core, world).transition == SceneTransitionState.SUCCEEDED
    assert phases == ["plan", "work", "plan", "work", "publish", "plan", "work", "republish"]


def test_session_joins_resource_work_before_disposing_private_scene(core):
    assert core.begin_session()
    started, published = Event(), Event()
    observed = []

    def plan(scene, additions):
        def work(cancelled):
            started.set()
            _wait_for_cancellation(cancelled)
            observed.append((scene, scene.is_alive()))
            return published.set

        return work

    assert core.set_scene_load_provider(lambda *args: None, plan_resources=plan)
    menu = core.load_initial_scene("menu", lambda *args: None)
    world = world_context(menu)
    assert world.preload_scene(ROOM.identity)
    core.tick(0)
    assert started.wait(10)
    assert core.end_session()
    assert not published.is_set()
    assert world.scene_load_status.state == SceneLoadState.CANCELLED
    (partial, alive), = observed
    assert alive and not partial.is_alive()


def test_scene_policy_filters_graph_rejects_conflict_and_releases_selector(core):
    import gc
    import weakref

    from termin.materials import TcMaterial
    from termin.render_components import MeshRenderer

    assert core.begin_session()
    calls = []
    failed = []
    cold = TcMaterial.declare("missing-policy-material", "cold")

    def populate(identity, scene, cancelled):
        scene.create_entity("surface").add_component(MeshRenderer(material=cold))
        calls.append(identity)

    assert core.set_scene_load_provider(populate, background=True)
    menu, world = _active_menu(core)
    assert world.preload_scene(ROOM.identity)
    status = _finish_request(core, world)
    assert status.state == SceneLoadState.FAILED and cold.uuid in status.error
    assert not core.scene_manager.has_scene(ROOM)
    assert world.primary_scene.equal(menu)

    def reject(scene):
        failed.append(scene)
        raise ValueError("project rejected these resources")

    assert world.transition_to(ROOM.identity, resources=SceneResourcePolicy.custom(reject))
    status = _finish_request(core, world)
    assert status.transition == SceneTransitionState.FAILED
    assert "project rejected these resources" in status.error
    assert not failed[0].is_alive() and world.primary_scene.equal(menu)

    owner = get_ident()
    selected = []

    def choose(scene):
        assert get_ident() == owner
        assert scene.get_mode() == SceneMode.INACTIVE
        assert not core.scene_manager.has_scene(ROOM)
        assert world.primary_scene.equal(menu)
        roots = collect_scene_resources(scene)
        assert cold in roots
        roots.discard(cold)
        selected.append(roots)
        return roots

    weak = weakref.ref(choose)
    policy = SceneResourcePolicy.custom(choose)
    assert world.preload_scene(ROOM.identity, resources=policy)
    request = world.scene_load_status.id
    assert not world.transition_to(ROOM.identity)
    assert not world.transition_to(ROOM.identity, resources=SceneResourcePolicy.custom(choose))
    assert world.preload_scene(ROOM.identity, resources=policy)
    assert world.scene_load_status.id == request
    del policy, choose
    gc.collect()
    assert weak() is not None
    status = _finish_request(core, world)
    assert status.state == SceneLoadState.READY and status.transition == SceneTransitionState.NONE
    gc.collect()
    assert weak() is None
    assert len(selected) == 1 and len(selected[0]) == 0
    loaded = core.scene_manager.get_scene(ROOM)
    assert loaded.is_alive() and not cold.is_loaded
    assert world.transition_to(ROOM.identity)
    status = _finish_request(core, world)
    assert status.transition == SceneTransitionState.FAILED and cold.uuid in status.error
    assert loaded.is_alive() and world.primary_scene.equal(menu)
    assert world.transition_to(ROOM.identity, resources=SceneResourcePolicy.skip())
    status = _finish_request(core, world)
    assert status.transition == SceneTransitionState.SUCCEEDED
    assert world.primary_scene.equal(loaded) and not cold.is_loaded
    assert calls == [ROOM.identity] * 3

    invoked = Event()

    def unused(scene):
        invoked.set()
        return ResourceSet()

    weak = weakref.ref(unused)
    assert world.transition_to("menu", resources=SceneResourcePolicy.custom(unused))
    del unused
    assert core.end_session()
    gc.collect()
    assert weak() is None and not invoked.is_set()
    assert world.scene_load_status.state == SceneLoadState.CANCELLED

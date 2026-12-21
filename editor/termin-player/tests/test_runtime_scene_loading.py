import json
from threading import Event
from time import monotonic, sleep

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.engine import EngineCore, SceneKey, SceneLoadState, SceneRole, SceneTransitionState, world_context
from termin.project_modules import runtime_scene
from termin.project_modules.runtime_scene import populate_runtime_scene, read_runtime_scene_document
from termin.scene import SceneMode, TcScene
from termin.scene.scene_document import new_derived_document, read_scene_document, write_scene_document
from termin.scene.scene_overrides import FieldAddress, SceneOverrides


@pytest.fixture
def room(tmp_path):
    path = tmp_path / "Room.scene"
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
def engine(room):
    bootstrap_player()
    engine = EngineCore()
    try:
        assert engine.begin_session()
        runtime_scene.install_project_scene_provider(engine, room.parent)
        yield engine
    finally:
        engine.scene_manager.set_on_before_scene_close(None)
        if engine.has_runtime_session:
            engine.end_session()
        engine.shutdown()
        shutdown_player()


@pytest.mark.parametrize("identity", ["../Room.scene", "./Room.scene", "Invalid.scene", "Missing.scene"])
def test_document_errors_leave_no_registered_scene(engine, room, identity):
    (room.parent / "Invalid.scene").write_text('{"scene":{"entities":false}}', encoding="utf-8")
    closed = []
    engine.scene_manager.set_on_before_scene_close(closed.append)
    with pytest.raises((OSError, ValueError)):
        read_runtime_scene_document(room.parent, identity)
    assert engine.load_initial_scene(identity) is None
    assert not engine.scene_manager.scene_entries()
    assert not engine.runtime_scenes()
    assert not closed


def test_populate_standalone_scene_leaves_registration_and_binding_to_owner(engine, room):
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
        assert not engine.runtime_scenes()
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


def test_populate_rejects_active_or_destroyed_scene_before_mutation(engine, room):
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


@pytest.mark.parametrize("startup", [True, False])
def test_provider_registers_only_after_population_and_exposes_startup_context(engine, room, startup, monkeypatch):
    from termin.glb_adapters import scene_animation_repair
    from termin.project_modules import runtime as project_modules

    manager = engine.scene_manager
    key = SceneKey(room.name, SceneRole.RUNTIME)
    events = []
    if not startup:
        live_key = SceneKey("Current.scene", SceneRole.RUNTIME)
        live = manager.create_scene(live_key)
        assert engine.bind_runtime_scene(live)
        context = world_context(live)

    def repair(data):
        events.append(("repair", manager.has_scene(key)))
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
        assert context.preload_scene(room.name)
        assert not manager.has_scene(key)
        engine.tick(0.0)
        scene = manager.get_scene(key)
        assert context.primary_scene is None
    assert scene is not None
    assert events == [
        ("repair", False),
        ("upgrade", "lamp-24", startup),
        ("light", "room-42", room, False, []),
    ]
    assert manager.key_of(scene) == key
    assert manager.get_scene_path(key) == str(room)
    assert scene.get_mode() == SceneMode.INACTIVE
    assert world_context(scene).valid
    assert [manager.key_of(item) for item in engine.runtime_scenes()] == [key]


def test_late_failure_destroys_only_provider_scene_without_registration_and_allows_retry(engine, room, monkeypatch):
    manager = engine.scene_manager
    key = SceneKey(room.name, SceneRole.RUNTIME)
    closed = []
    loaded = []

    def fail(scene, path):
        loaded.append(scene)
        raise RuntimeError("lighting failed")

    monkeypatch.setattr(runtime_scene, "apply_baked_lighting", fail)
    manager.set_on_before_scene_close(closed.append)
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
    assert not loaded[-1].is_alive()
    assert not manager.has_scene(key)
    assert not engine.runtime_scenes()

    monkeypatch.setattr(runtime_scene, "apply_baked_lighting", lambda scene, path: False)
    retry = engine.load_initial_scene(room.name)
    assert retry is not None and world_context(retry).valid
    assert retry.find_entity_by_name("Lamp").uuid == "lamp-24"
    assert engine.end_session()
    assert closed == [key]
    assert not retry.is_alive()


def test_initial_load_without_a_session_never_registers_a_scene(engine, room):
    manager = engine.scene_manager
    assert engine.end_session()
    closed = []
    manager.set_on_before_scene_close(closed.append)
    key = SceneKey(room.name, SceneRole.RUNTIME)
    assert engine.load_initial_scene(room.name) is None
    assert not closed
    assert not manager.has_scene(key)
    assert not engine.runtime_scenes()


def test_session_ends_only_its_own_scenes_and_preserves_external_bindings_for_their_owner(engine, room):
    manager = engine.scene_manager
    owned = engine.load_initial_scene(room.name)
    assert owned is not None
    key = manager.key_of(owned)
    external = manager.create_scene(SceneKey("Borrowed.scene", SceneRole.RUNTIME))
    assert engine.bind_runtime_scene(external)
    authoring = manager.create_scene(SceneKey(room.name, SceneRole.AUTHORING))
    assert [manager.key_of(scene) for scene in engine.runtime_scenes()] == [key]

    closed = []
    manager.set_on_before_scene_close(closed.append)
    assert engine.end_session()
    assert closed == [key]
    assert not owned.is_alive()
    assert not engine.runtime_scenes()
    assert external.is_alive() and manager.is_registered(external)
    assert not world_context(external).valid
    assert authoring.is_alive() and manager.is_registered(authoring)


def _finish_request(engine, world):
    deadline = monotonic() + 10
    while world.scene_load_status.pending:
        engine.tick(0.0)
        if monotonic() >= deadline:
            pytest.fail("Scene request timed out")
        sleep(0.001)
    return world.scene_load_status


@pytest.mark.parametrize("start_in_layer", [False, True])
def test_transition_keeps_base_and_layer_separate_with_shared_entity_uuids(engine, room, night, start_in_layer):
    original = {path: path.read_bytes() for path in (room, night.path)}
    first, second = (night.path, room) if start_in_layer else (room, night.path)
    initial = engine.load_initial_scene(first.name)
    assert initial is not None and initial.get_mode() == SceneMode.INACTIVE
    world = world_context(initial)
    for path in (first, second, first):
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

    current = engine.load_initial_scene("menu", lambda *args: None)
    world = world_context(current)
    assert world.transition_to("menu")
    assert _finish_request(engine, world).transition == SceneTransitionState.SUCCEEDED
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


def test_background_project_load_prepares_one_private_scene_and_joins_transition(engine, room, monkeypatch):
    assert engine.end_session()
    assert engine.begin_session()
    runtime_scene.install_project_scene_provider(engine, room.parent, background=True)
    menu = engine.load_initial_scene("menu", lambda identity, scene, cancelled: None)
    world = world_context(menu)
    assert world.transition_to("menu")
    engine.tick(0.0)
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
        for _ in range(4):
            engine.tick(0.01)
            assert world.primary_scene.equal(menu)
            assert world.scene_load_status.state == SceneLoadState.LOADING
            assert world.scene_load_status.id == queued.id
            assert world.scene_identities == ("menu",)
            assert not engine.scene_manager.has_scene(SceneKey(room.name, SceneRole.RUNTIME))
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
def test_provider_failure_retry_and_external_reuse_of_loaded_scene_key(engine, room, background):
    assert engine.end_session()
    assert engine.begin_session()
    runtime_scene.install_project_scene_provider(engine, room.parent, background=background)
    menu = engine.load_initial_scene(room.name)
    world = world_context(menu)
    missing = room.parent / "Next.scene"
    key = SceneKey(missing.name, SceneRole.RUNTIME)
    assert world.preload_scene(missing.name)
    failed = _finish_request(engine, world)
    assert failed.state == SceneLoadState.FAILED and missing.name in failed.error
    assert not engine.scene_manager.has_scene(key)
    missing.write_text('{"scene":{"uuid":"retry","entities":[]}}')
    assert world.preload_scene(missing.name)
    done = _finish_request(engine, world)
    assert done.id != failed.id and done.state == SceneLoadState.READY
    loaded = engine.scene_manager.get_scene(key)
    assert loaded.uuid == "retry"
    assert engine.scene_manager.close_scene(loaded)
    replacement = engine.scene_manager.create_scene(key)
    assert engine.end_session()
    assert not menu.is_alive() and not loaded.is_alive()
    assert replacement.is_alive() and engine.scene_manager.is_registered(replacement)


@pytest.mark.parametrize("shutdown", [False, True])
def test_end_session_wakes_python_provider_before_disposing_partial_scene(engine, night, shutdown, monkeypatch):
    assert engine.end_session()
    assert engine.begin_session()
    started, acknowledged = Event(), Event()
    observed = []

    def paused(scene, document, *, cancelled, **options):
        observed.append((scene, document))
        started.set()
        deadline = monotonic() + 10
        while not cancelled():
            if monotonic() > deadline:
                raise TimeoutError("Provider did not observe cancellation")
            sleep(0.001)
        populate_runtime_scene(scene, document, cancelled=cancelled, **options)
        if scene.entity_count() == 0:
            acknowledged.set()

    monkeypatch.setattr(runtime_scene, "populate_runtime_scene", paused)
    runtime_scene.install_project_scene_provider(engine, night.path.parent, background=True)
    assert not engine.set_scene_load_provider(lambda *args: None)
    menu = engine.load_initial_scene("menu", lambda identity, scene, cancelled: None)
    world = world_context(menu)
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
    assert acknowledged.is_set()
    assert world.scene_load_status.state == SceneLoadState.CANCELLED
    (partial, document), = observed
    assert document.path == night.path and document.data["uuid"] == night.uuid
    assert [node["uuid"] for node in document.data["entities"]] == ["lamp-24"]
    assert not partial.is_alive()
    assert not engine.scene_manager.scene_entries()


def test_simulation_skips_frame_preparation_but_accepts_explicit_resource_selection(engine, room):
    from termin.engine import ResourceSet, SceneResourcePolicy

    assert engine.end_session()
    assert engine.begin_session(render=False)
    selected = []

    def choose(scene):
        selected.append(scene.name)
        return ResourceSet()

    def unexpected_plan(scene, additions):
        raise AssertionError("A simulation requested frame resources")

    assert engine.set_scene_load_provider(lambda *args: None, plan_resources=unexpected_plan)
    menu = engine.load_initial_scene("menu")
    world = world_context(menu)
    assert world.transition_to("menu")
    engine.tick(0)
    assert world.primary_scene.equal(menu)
    assert world.preload_scene(room.name)
    request = world.scene_load_status.id
    assert world.transition_to(room.name, resources=SceneResourcePolicy.skip())
    assert world.scene_load_status.id == request
    assert _finish_request(engine, world).transition == SceneTransitionState.SUCCEEDED
    assert not engine.render_topology.is_attached(world.primary_scene)
    assert world.transition_to("menu", resources=SceneResourcePolicy.custom(choose))
    assert _finish_request(engine, world).transition == SceneTransitionState.SUCCEEDED
    assert selected == ["menu"]
    assert world.primary_scene.equal(menu)
    assert not engine.render_topology.is_attached(menu)


@pytest.mark.parametrize("background", [False, True])
def test_provider_resource_plan_runs_only_for_automatic_requests(engine, room, background):
    from threading import get_ident

    from termin.engine import ResourceSet, SceneResourcePolicy

    assert engine.end_session()
    assert engine.begin_session()
    owner = get_ident()
    phases = []
    target = SceneKey(room.name, SceneRole.RUNTIME)

    def plan(scene, additions):
        assert get_ident() == owner and len(additions) == 0
        phases.append("plan")
        existing = engine.scene_manager.has_scene(target)

        def work(cancelled):
            assert get_ident() != owner and not cancelled()
            phases.append("work")
            if len(phases) == 2:
                raise ValueError("invalid animation")

            def publish():
                assert get_ident() == owner
                assert scene.get_mode() == SceneMode.INACTIVE
                assert engine.scene_manager.has_scene(target) == existing
                assert world.primary_scene.equal(menu)
                phases.append("republish" if existing else "publish")

            return publish

        return work

    assert engine.set_scene_load_provider(lambda *args: None, background=background, plan_resources=plan)
    menu = engine.load_initial_scene("menu", lambda *args: None)
    world = world_context(menu)
    assert world.transition_to("menu", resources=SceneResourcePolicy.skip())
    engine.tick(0)
    assert world.preload_scene(room.name)
    status = _finish_request(engine, world)
    assert status.state == SceneLoadState.FAILED and "invalid animation" in status.error
    assert not engine.scene_manager.has_scene(target)
    assert world.preload_scene(room.name)
    assert _finish_request(engine, world).state == SceneLoadState.READY
    assert world.preload_scene(room.name, resources=SceneResourcePolicy.custom(lambda scene: ResourceSet()))
    assert _finish_request(engine, world).state == SceneLoadState.READY
    assert world.transition_to(room.name)
    assert _finish_request(engine, world).transition == SceneTransitionState.SUCCEEDED
    assert phases == ["plan", "work", "plan", "work", "publish", "plan", "work", "republish"]


def test_session_joins_resource_work_before_disposing_private_scene(engine, room):
    assert engine.end_session()
    assert engine.begin_session()
    started, stopped, published = Event(), Event(), Event()
    observed = []

    def plan(scene, additions):
        observed.append(scene)

        def work(cancelled):
            started.set()
            deadline = monotonic() + 10
            while not cancelled():
                if monotonic() > deadline:
                    raise TimeoutError("Resource work did not observe cancellation")
                sleep(0.001)
            stopped.set()
            return published.set

        return work

    assert engine.set_scene_load_provider(lambda *args: None, plan_resources=plan)
    menu = engine.load_initial_scene("menu", lambda *args: None)
    world = world_context(menu)
    assert world.preload_scene(room.name)
    engine.tick(0)
    assert started.wait(10)
    assert engine.end_session()
    assert stopped.is_set() and not published.is_set()
    assert world.scene_load_status.state == SceneLoadState.CANCELLED
    assert not observed[0].is_alive()


def test_unregister_transfers_ownership_even_if_same_handle_returns(engine, room):
    manager = engine.scene_manager
    scene = engine.load_initial_scene(room.name)
    key = manager.key_of(scene)
    assert manager.unregister_scene(key)
    assert manager.register_scene(key, scene.scene_handle())
    assert not engine.runtime_scenes()
    assert engine.end_session()
    assert scene.is_alive() and manager.is_registered(scene)
    assert not world_context(scene).valid


@pytest.mark.parametrize("background", [False, True])
def test_scene_policy_filters_graph_rejects_conflict_and_releases_selector(engine, room, background):
    import gc
    import weakref
    from threading import get_ident

    from termin.engine import SceneResourcePolicy, collect_scene_resources
    from termin.materials import TcMaterial
    from termin.render_components import MeshRenderer

    assert engine.end_session()
    assert engine.begin_session()
    calls = []
    failed = []
    target = SceneKey(room.name, SceneRole.RUNTIME)
    cold = TcMaterial.declare("missing-policy-material", "cold")

    def populate(identity, scene, cancelled):
        scene.create_entity("surface").add_component(MeshRenderer(material=cold))
        calls.append(identity)

    assert engine.set_scene_load_provider(populate, background=background)
    menu = engine.load_initial_scene("menu", lambda *args: None)
    world = world_context(menu)
    assert world.transition_to("menu")
    engine.tick(0)
    assert world.preload_scene(room.name)
    status = _finish_request(engine, world)
    assert status.state == SceneLoadState.FAILED and cold.uuid in status.error
    assert not engine.scene_manager.has_scene(target)
    assert world.primary_scene.equal(menu)

    def reject(scene):
        failed.append(scene)
        raise ValueError("project rejected these resources")

    assert world.transition_to(room.name, resources=SceneResourcePolicy.custom(reject))
    status = _finish_request(engine, world)
    assert status.transition == SceneTransitionState.FAILED
    assert "project rejected these resources" in status.error
    assert not failed[0].is_alive() and world.primary_scene.equal(menu)

    owner = get_ident()
    selected = []

    def choose(scene):
        assert get_ident() == owner
        assert scene.get_mode() == SceneMode.INACTIVE
        assert not engine.scene_manager.has_scene(target)
        assert world.primary_scene.equal(menu)
        roots = collect_scene_resources(scene)
        assert cold in roots
        roots.discard(cold)
        selected.append(roots)
        return roots

    weak = weakref.ref(choose)
    policy = SceneResourcePolicy.custom(choose)
    assert world.preload_scene(room.name, resources=policy)
    request = world.scene_load_status.id
    assert not world.transition_to(room.name)
    assert not world.transition_to(room.name, resources=SceneResourcePolicy.custom(choose))
    assert world.preload_scene(room.name, resources=policy)
    assert world.scene_load_status.id == request
    del policy, choose
    gc.collect()
    assert weak() is not None
    status = _finish_request(engine, world)
    assert status.state == SceneLoadState.READY and status.transition == SceneTransitionState.NONE
    gc.collect()
    assert weak() is None
    assert len(selected) == 1 and len(selected[0]) == 0
    loaded = engine.scene_manager.get_scene(target)
    assert loaded.is_alive() and not cold.is_loaded
    assert world.transition_to(room.name)
    status = _finish_request(engine, world)
    assert status.transition == SceneTransitionState.FAILED and cold.uuid in status.error
    assert loaded.is_alive() and world.primary_scene.equal(menu)
    assert world.transition_to(room.name, resources=SceneResourcePolicy.skip())
    status = _finish_request(engine, world)
    assert status.transition == SceneTransitionState.SUCCEEDED
    assert world.primary_scene.equal(loaded) and not cold.is_loaded
    assert calls == [room.name] * 3

    def unused(scene):
        raise AssertionError("A queued selector ran during shutdown")

    weak = weakref.ref(unused)
    assert world.transition_to("menu", resources=SceneResourcePolicy.custom(unused))
    del unused
    assert engine.end_session()
    gc.collect()
    assert weak() is None
    assert world.scene_load_status.state == SceneLoadState.CANCELLED

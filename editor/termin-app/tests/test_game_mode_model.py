import json
from types import SimpleNamespace
from unittest.mock import DEFAULT, Mock, call, patch

import pytest

from termin.bootstrap import bootstrap_runtime
from termin.editor_core.editor_scene_attachment import EditorSceneAttachment
from termin.editor_core.game_mode_model import GameModeModel
from termin.editor_core.game_mode_session_connectors import EditorGameModeConnector
from termin.editor_core.render_scene_session import RenderSceneSession
from termin.editor_core.rendering_model import RenderingModel
from termin.engine import (
    EngineCore,
    SceneKey,
    SceneMode,
    SceneRole,
    WorldController,
    create_world_controller,
    publish_world_controllers,
    unregister_python_world_controller_owner,
    world_context,
)
from termin.scene import PythonComponent


EDITOR = SceneKey("Editor", SceneRole.AUTHORING)
RUNTIME = SceneKey("Editor", SceneRole.RUNTIME)


@pytest.fixture
def engine():
    bootstrap_runtime()
    engine = EngineCore()
    try:
        yield engine
    finally:
        assert engine.shutdown()


class _Play:
    def __init__(self, engine, *, project=None, key=EDITOR, **options):
        self.engine = engine
        self.scenes = engine.scene_manager
        self.topology = engine.rendering_manager.topology
        self.key = key
        self.runtime_key = SceneKey(key.identity, SceneRole.RUNTIME)
        self.authoring = self.scenes.create_scene(key, [])
        assert self.scenes.set_mode(key, SceneMode.STOP)

        self.view = Mock(spec=EditorSceneAttachment)
        self.connector = EditorGameModeConnector(self.scenes, self.view)
        session = RenderSceneSession(
            self.scenes, RenderingModel(engine.rendering_manager), SimpleNamespace(displays=[]),
            sync_viewports=lambda: None, request_render=lambda: None,
        )
        assert session.attach(key)
        self.render = Mock(spec=RenderSceneSession, wraps=session)
        self.model = GameModeModel(
            engine, self.connector, self.render,
            get_editor_scene_name=lambda: key.identity,
            get_project_path=lambda: str(project) if project else None,
            **options,
        )

    def start(self):
        assert self.model.set_game_mode(True)
        assert self.engine.has_runtime_session
        return world_context(self.scenes.get_scene(self.runtime_key))

    def tick(self, expected=None):
        expected = expected or self.runtime_key
        self.engine.tick_and_render(0)
        self.model.refresh_primary_scene()
        assert self.model.is_game_ready
        assert self.model.game_scene_name == expected.identity
        scene = self.scenes.get_scene(expected)
        self.check_displayed(scene)
        return scene

    def check_displayed(self, scene):
        assert self.topology.is_attached(scene)
        self.view.attach.assert_called()
        self.render.reconcile_attached_scene.assert_called()
        assert self.view.attach.call_args.args[0].equal(scene)
        assert self.render.reconcile_attached_scene.call_args.args[0].equal(scene)

    def check_stopped(self):
        assert not self.model.is_game_mode and not self.engine.has_runtime_session
        assert self.scenes.get_scene(self.key).equal(self.authoring)
        assert self.scenes.get_mode(self.key) == SceneMode.STOP
        assert self.topology.is_attached(self.authoring)

    def check_rejected_start(self):
        assert not self.model.set_game_mode(True)
        self.check_stopped()
        assert not self.scenes.has_scene(self.runtime_key)
        self.view.attach.assert_not_called()

    def stop(self):
        assert self.model.set_game_mode(False)
        self.check_stopped()
        assert not self.scenes.has_scene(self.runtime_key)
        self.check_displayed(self.authoring)


def test_game_mode_model_routes_play_pause_and_stop_through_engine_session(engine):
    expanded = ["entity-a", "entity-b"]
    tree = SimpleNamespace(get_expanded_entity_uuids=lambda: expanded.copy())
    game = _Play(engine, scene_tree_controller=tree)
    model = game.model
    states, modes = [], []
    model.state_changed.connect(
        lambda m: states.append((m.is_game_mode, m.is_game_ready, m.is_game_paused))
    )
    model.mode_entered.connect(
        lambda playing, scene, ids: modes.append((playing, game.scenes.key_of(scene), ids))
    )

    game.start()
    assert model.set_game_mode(True)
    assert model.is_game_mode and not model.is_game_ready
    assert model.game_scene_name == "Editor"
    for key in (EDITOR, RUNTIME):
        assert game.scenes.has_scene(key)
        assert game.scenes.get_mode(key) == SceneMode.INACTIVE
    assert not game.topology.is_attached(game.authoring)
    assert game.render.method_calls == [
        call.sync_scene_render_state(EDITOR), call.detach(EDITOR, save_state=False),
    ]
    game.view.attach.assert_not_called()
    assert states == [(True, False, False)] and modes == []

    game.tick()
    assert game.scenes.get_mode(RUNTIME) == SceneMode.PLAY
    assert modes == [(True, RUNTIME, expanded)]
    assert model.set_pause(True)
    assert model.set_pause(True)
    assert model.is_game_paused and engine.has_runtime_session
    assert game.scenes.get_mode(RUNTIME) == SceneMode.STOP
    assert model.set_pause(False)
    assert not model.is_game_paused
    assert game.scenes.get_mode(RUNTIME) == SceneMode.PLAY

    assert model.request_stop_play()
    assert model.is_game_mode
    model.refresh_primary_scene()
    assert not model.request_stop_play()
    game.stop()  # A second Stop must be a no-op.
    game.render.attach.assert_called_once_with(EDITOR)
    assert modes == [(True, RUNTIME, expanded), (False, EDITOR, expanded)]
    assert states == [
        (True, False, False), (True, True, False), (True, True, True),
        (True, True, False), (False, False, False),
    ]


def test_failed_initial_resource_preparation_restores_authoring(engine):
    from termin.materials import TcMaterial
    from termin.render_components import MeshRenderer

    game = _Play(engine)
    game.start()
    runtime = game.scenes.get_scene(RUNTIME)
    cold = TcMaterial.declare("missing-play-resource", "missing")
    runtime.create_entity("missing").add_component(MeshRenderer(material=cold))
    game.model.refresh_primary_scene()
    assert game.model.is_game_mode and not game.model.is_game_ready
    engine.tick(0)
    game.model.refresh_primary_scene()
    game.check_stopped()
    game.check_displayed(game.authoring)
    assert not runtime.is_alive()


def test_game_mode_model_blocks_play_when_code_prepare_fails(engine):
    game = _Play(engine, prepare_code_for_play=lambda: False)
    game.check_rejected_start()
    assert not game.render.method_calls


def test_selected_controller_starts_before_runtime_copy_and_stops_before_close(engine):
    owner = "editor-game-mode-controller-owner"
    events = []

    class EditorDirector(WorldController):
        def start(self, _context):
            events.append(("start", engine.scene_manager.has_scene(RUNTIME)))

        def stop(self, _context):
            events.append(("stop", engine.scene_manager.has_scene(RUNTIME)))

    def create_controller():
        events.append("create")
        return create_world_controller("EditorDirector", owner)

    publish_world_controllers([EditorDirector], owner=owner)
    try:
        game = _Play(
            engine,
            prepare_code_for_play=lambda: events.append("modules ready") or True,
            create_controller_for_play=create_controller,
        )
        game.start()
        assert events == ["modules ready", "create", ("start", False)]
        game.tick()
        game.stop()
        assert events == ["modules ready", "create", ("start", False), ("stop", True)]
    finally:
        unregister_python_world_controller_owner(owner)


def test_failed_play_setup_ends_session_and_restores_authoring_scene(engine):
    game = _Play(engine)
    game.render.detach.side_effect = RuntimeError("injected render detach failure")
    game.check_rejected_start()
    assert game.render.method_calls == [
        call.sync_scene_render_state(EDITOR), call.detach(EDITOR, save_state=False),
    ]


def test_scene_provider_setup_failure_ends_session_before_copy(engine, tmp_path, monkeypatch):
    from termin.project_modules import runtime_scene

    game = _Play(engine, project=tmp_path)
    calls = []

    def reject_provider(current_engine, project_path):
        calls.append((current_engine.has_runtime_session, project_path))
        raise RuntimeError("injected scene provider failure")

    monkeypatch.setattr(runtime_scene, "install_project_scene_provider", reject_provider)
    game.check_rejected_start()
    assert calls == [(True, str(tmp_path))]
    assert not game.render.method_calls


def test_failed_play_name_collision_preserves_preexisting_runtime_scene(engine):
    game = _Play(engine)
    existing = game.scenes.create_scene(RUNTIME, [])
    assert game.scenes.set_mode(RUNTIME, SceneMode.STOP)
    assert not game.model.set_game_mode(True)
    game.check_stopped()
    assert game.scenes.get_scene(RUNTIME).equal(existing)
    assert game.scenes.key_of(existing) == RUNTIME
    assert game.scenes.get_mode(RUNTIME) == SceneMode.STOP
    game.view.attach.assert_not_called()
    assert game.render.method_calls == [call.sync_scene_render_state(EDITOR)]


def test_editor_presentation_failure_does_not_roll_back_committed_primary(engine):
    game = _Play(engine)
    world = game.start()
    runtime = game.scenes.get_scene(RUNTIME)
    with patch.object(game.connector, "attach_editor_to_scene", return_value=False) as attach:
        engine.tick_and_render(0)
        game.model.refresh_primary_scene()
        attach.assert_called_once_with(
            RUNTIME, restore_state=False, transfer_camera_state=True, update_editor_scene_name=False,
        )
    game.view.attach.assert_not_called()
    assert world.primary_scene.equal(runtime)
    assert game.topology.is_attached(runtime)
    assert game.scenes.get_mode(RUNTIME) == SceneMode.PLAY
    assert game.model.is_game_mode
    game.stop()


def test_stop_releases_borrowed_primary_without_destroying_it(engine):
    game = _Play(engine)
    world = game.start()
    game.tick()
    key = SceneKey("Secondary", SceneRole.RUNTIME)
    secondary = game.scenes.create_scene(key, [])
    assert engine.bind_runtime_scene(secondary)
    assert world.transition_to(key.identity)
    assert game.tick(key).equal(secondary)
    assert game.scenes.get_mode(RUNTIME) == SceneMode.INACTIVE
    assert game.scenes.get_mode(key) == SceneMode.PLAY

    game.stop()
    assert not world.valid
    assert game.scenes.get_scene(key).equal(secondary)
    assert game.scenes.get_mode(key) == SceneMode.INACTIVE
    assert not game.topology.is_attached(secondary)


def test_game_mode_model_loads_project_scene_in_transition_tick(engine, tmp_path):
    key = SceneKey("Secondary.scene", SceneRole.RUNTIME)
    (tmp_path / key.identity).write_text(
        json.dumps({"version": "1.0", "scene": {"entities": []}}), encoding="utf-8",
    )
    game = _Play(engine, project=tmp_path)
    world = game.start()
    engine.tick_and_render(0)
    assert world.transition_to(key.identity)
    assert not game.scenes.has_scene(key)
    secondary = game.tick(key)
    assert world.primary_scene.equal(secondary)
    assert world.scene_identities == ("Editor", key.identity)

    game.view.attach.reset_mock()
    game.render.attach.side_effect = [RuntimeError("injected render attach failure"), DEFAULT]
    assert not game.model.set_game_mode(False)
    game.render.attach.assert_called_once_with(EDITOR)
    assert engine.has_runtime_session and game.model.is_game_ready
    assert world.primary_scene.equal(secondary)
    game.check_displayed(secondary)

    game.stop()
    assert not world.valid
    assert not game.scenes.has_scene(key)


def test_repeated_play_stop_leaves_unbound_runtime_scenes_alone(engine, tmp_path):
    game = _Play(engine, project=tmp_path)
    before = SceneKey("Persistent", SceneRole.RUNTIME)
    during = SceneKey("Foreign", SceneRole.RUNTIME)
    persistent = game.scenes.create_scene(before, [])
    for cycle in range(3):
        game.start()
        game.tick()
        if cycle == 0:
            foreign = game.scenes.create_scene(during, [])
            assert game.scenes.set_mode(during, SceneMode.STOP)
        game.stop()
        assert game.scenes.get_scene(before).equal(persistent)
        assert game.scenes.get_mode(before) == SceneMode.INACTIVE
        assert game.scenes.get_scene(during).equal(foreign)
        assert game.scenes.get_mode(during) == SceneMode.STOP


class _SceneActiveProbe(PythonComponent):
    def __init__(self):
        super().__init__()
        self.active_count = 0
        self.inactive_count = 0

    def on_scene_active(self) -> None:
        self.active_count += 1

    def on_scene_inactive(self) -> None:
        self.inactive_count += 1


def test_editor_view_reuses_target_without_driving_scene_lifecycle(engine):
    from termin.editor._editor_native import EditorCameraComponent
    from termin.render import DebugGeometryTypeRegistration, scene_render_mount
    from termin.render_framework import RenderPipeline
    from termin.viewport import Viewport

    EditorCameraComponent.register_type()
    debug_id = "tests.editor.game-mode-debug"
    registration = DebugGeometryTypeRegistration(debug_id, "Play Probe", "Tests", False)
    assert registration
    scenes = engine.scene_manager
    authoring = scenes.create_scene(EDITOR, [])
    runtime = scenes.create_scene(RUNTIME, [])
    editor_probe, game_probe = _SceneActiveProbe(), _SceneActiveProbe()
    authoring.create_entity("AuthoringProbe").add_component(editor_probe)
    runtime.create_entity("GameProbe").add_component(game_probe)
    scene_render_mount(authoring).set_debug_geometry_enabled(debug_id, True)
    assert not scene_render_mount(runtime).debug_geometry_enabled(debug_id)

    display = Mock(viewports=[])
    display.create_viewport.side_effect = lambda scene, camera, rect: Viewport("Editor", scene, rect=rect)
    display.remove_viewport.side_effect = lambda vp: vp.destroy()
    rendering = Mock()
    rendering.get_viewport_state.return_value = None
    pipeline = RenderPipeline("Editor test")
    attachment = EditorSceneAttachment(display, rendering, Mock(), lambda: pipeline)
    try:
        attachment.attach(authoring, restore_state=False)
        target = attachment.viewport.render_target
        assert editor_probe.active_count == 0
        assert scenes.set_mode(EDITOR, SceneMode.STOP)
        assert editor_probe.active_count == 1

        attachment.attach(runtime, transfer_camera_state=True)
        assert attachment.scene.equal(runtime)
        assert scene_render_mount(runtime).debug_geometry_enabled(debug_id)
        current = attachment.viewport.render_target
        assert (current.index, current.generation) == (target.index, target.generation)
        assert target.alive and target.scene.equal(runtime)
        assert target.camera is attachment.camera
        assert target.pipeline.name == "Editor test"
        assert target.dynamic_resolution and target.locked
        rendering.attach_scene.assert_not_called()
        rendering._viewport_list.refresh.assert_called()
        rendering._refresh_render_targets.assert_called()
        assert game_probe.active_count == 0
        assert scenes.set_mode(RUNTIME, SceneMode.PLAY)
        assert game_probe.active_count == 1

        attachment.attach(authoring, restore_state=False)
        assert editor_probe.active_count == 1 and editor_probe.inactive_count == 0
        assert scenes.set_mode(EDITOR, SceneMode.INACTIVE)
        assert editor_probe.inactive_count == 1
        attachment.attach(authoring, restore_state=False)
        assert editor_probe.active_count == 1
        assert scenes.set_mode(EDITOR, SceneMode.STOP)
        assert editor_probe.active_count == 2
    finally:
        attachment.close(save_state=False)
    assert not target.alive


def test_play_copy_retains_unsaved_changes_and_scene_file_provenance(engine, tmp_path, monkeypatch):
    from termin.project_modules import runtime_scene

    provider = Mock()
    monkeypatch.setattr(runtime_scene, "install_project_scene_provider", provider)
    game = _Play(engine)
    scene = game.authoring
    scene.uuid = "saved-editor-scene"
    unsaved = scene.create_entity("Only in authoring memory")
    path = str(tmp_path / "Scenes" / "Main.scene")
    game.scenes.set_scene_path(EDITOR, path)

    world = game.start()
    provider.assert_not_called()
    runtime = game.scenes.get_scene(RUNTIME)
    assert runtime.source_path == game.scenes.get_scene_path(RUNTIME) == path
    assert runtime.uuid == scene.uuid
    assert runtime.get_entity(unsaved.uuid).name == unsaved.name
    runtime.get_entity(unsaved.uuid).name = "Changed during Play"
    game.tick()
    for _ in range(2):
        assert world.replace_scene("Editor", "Editor")
        previous, runtime = runtime, game.tick()
        assert not previous.is_alive()
        assert world.primary_scene.equal(runtime)
        assert runtime.uuid == scene.uuid and runtime.source_path == path
        assert runtime.get_entity(unsaved.uuid).name == "Only in authoring memory"
        runtime.get_entity(unsaved.uuid).name = "Another attempt"
        assert len(engine.runtime_scenes()) == 1
    game.stop()
    assert unsaved.name == "Only in authoring memory"
    assert scene.source_path == game.scenes.get_scene_path(EDITOR) == path


def test_play_uses_open_layer_but_transitions_read_saved_documents(engine, tmp_path):
    from termin.editor_core.scene_editing_session import SceneEditingSession
    from termin.editor_core.undo_stack import UndoStack
    from termin.scene.scene_document import new_derived_document, read_scene_document, write_scene_document
    from termin.scene.scene_overrides import FieldAddress, SceneOverrides

    path = tmp_path / "City.generated.scene"
    path.write_text(json.dumps({"scene": {"uuid": "generated", "entities": [
        {"uuid": "lamp", "name": "Lamp"}, {"uuid": "tree", "name": "Tree"},
    ]}}), encoding="utf-8")
    base = read_scene_document(path)
    position = FieldAddress("lamp", None, "transform.position")
    layer = SceneOverrides("City").set(position, [1, 0, 0])
    city = new_derived_document(tmp_path, "City.scene", base).with_overrides(layer.local)
    night = new_derived_document(tmp_path, "Night.scene", city)
    for doc in (city, night):
        write_scene_document(doc)
    original = {doc.path: doc.path.read_bytes() for doc in (base, city, night)}


    game = _Play(engine, project=tmp_path, key=SceneKey(city.path.name, SceneRole.AUTHORING))
    scene = game.authoring
    editing = SceneEditingSession((base, city))
    scene.uuid = city.uuid
    scene.load_from_data(editing.project(), update_settings=True)
    game.scenes.set_scene_path(game.key, str(city.path))
    editing.attach(scene)
    history = UndoStack()
    history.push(editing.edit_fields({position: [2, 0, 0]}, "Move lamp"))
    history.push(editing.suppression_action("tree", None, True))
    assert editing.dirty

    def check_city(current):
        assert current.uuid == city.uuid and current.source_path == str(city.path)
        assert current.get_entity("lamp").name == "Lamp"
        assert list(current.get_entity("lamp").transform.local_pose().lin) == [2, 0, 0]
        assert current.get_entity("tree") is None

    world = game.start()
    runtime = game.tick()
    check_city(runtime)
    runtime.get_entity("lamp").name = "Gameplay"
    assert world.transition_to(night.path.name)
    saved = game.tick(SceneKey(night.path.name, SceneRole.RUNTIME))
    assert saved.uuid == night.uuid
    assert list(saved.get_entity("lamp").transform.local_pose().lin) == [1, 0, 0]
    assert saved.get_entity("tree") is not None
    assert world.transition_to(city.path.name)
    assert game.tick().equal(runtime)
    assert world.replace_scene(city.path.name, city.path.name)
    restarted = game.tick()
    assert not runtime.is_alive() and saved.is_alive()
    check_city(restarted)

    game.stop()
    assert not restarted.is_alive() and not saved.is_alive()
    assert editing.scene.equal(scene) and editing.dirty
    check_city(scene)
    history.undo()
    history.undo()
    assert not editing.dirty and scene.get_entity("tree") is not None
    assert list(scene.get_entity("lamp").transform.local_pose().lin) == [1, 0, 0]
    assert {file: file.read_bytes() for file in original} == original

from termin.editor_core.game_mode_session_connectors import (
    EditorGameModeConnector,
)
from termin.engine import SceneKey, SceneRole


class _SceneManager:
    def __init__(self, scene) -> None:
        self.scene = scene

    def get_scene(self, key):
        return self.scene if key == SceneKey("Scene", SceneRole.RUNTIME) else None


class _EditorSession:
    def __init__(self) -> None:
        self.calls = []
        self.scene = None

    def attach(self, scene, **options):
        self.scene = scene
        self.calls.append(("attach", scene, options))
        return True

    def detach(self, **options):
        self.scene = None
        self.calls.append(("detach", options))
        return True


def test_game_mode_session_connectors_preserve_transition_options() -> None:
    scene = object()
    editor_session = _EditorSession()
    editor = EditorGameModeConnector(_SceneManager(scene), editor_session)
    assert editor.attach_editor_to_scene(
        SceneKey("Scene", SceneRole.RUNTIME),
        restore_state=False,
        transfer_camera_state=True,
        update_editor_scene_name=False,
    )
    assert editor.detach_editor_from_scene(
        save_state=True,
        clear_editor_scene_name=False,
    )
    assert editor_session.calls == [
        (
            "attach",
            scene,
            {"restore_state": False, "transfer_camera_state": True},
        ),
        ("detach", {"save_state": True}),
    ]


def test_restart_detaches_only_the_displayed_runtime_instance_before_destruction():
    from termin.bootstrap import bootstrap_runtime
    from termin.engine import EngineCore, world_context

    bootstrap_runtime()
    engine = EngineCore()
    manager = engine.scene_manager
    session = _EditorSession()
    connector = EditorGameModeConnector(manager, session)
    manager.set_on_before_scene_close(connector.before_scene_close)
    key = SceneKey("Entry", SceneRole.RUNTIME)
    try:
        assert engine.begin_session()
        assert engine.set_scene_load_provider(lambda *_: None)
        initial = engine.load_initial_scene(key.identity)
        world = world_context(initial)
        assert world.transition_to(key.identity)
        engine.tick(0)
        session.attach(initial)
        unrelated = manager.create_scene(SceneKey("Other", SceneRole.RUNTIME))
        assert manager.close_scene(unrelated)
        assert session.scene is initial
        assert world.replace_scene(key.identity, key.identity)
        engine.tick(0)
        assert not initial.is_alive()
        assert session.scene is None
        assert session.calls[-1] == ("detach", {"save_state": False})
        assert manager.get_scene(key).equal(world.primary_scene)
    finally:
        manager.set_on_before_scene_close(None)
        engine.shutdown()

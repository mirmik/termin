from unittest.mock import Mock

from termin.bootstrap import bootstrap_runtime
from termin.editor_core.editor_scene_attachment import EditorSceneAttachment
from termin.editor_core.game_mode_session_connectors import EditorGameModeConnector
from termin.engine import EngineCore, SceneKey, SceneRole, world_context


def test_restart_detaches_only_the_displayed_runtime_instance_before_destruction():
    bootstrap_runtime()
    engine = EngineCore()
    manager = engine.scene_manager
    view = Mock(spec=EditorSceneAttachment, scene=None)
    connector = EditorGameModeConnector(manager, view)
    manager.set_on_before_scene_close(connector.before_scene_close)
    key = SceneKey("Entry", SceneRole.RUNTIME)
    try:
        assert engine.begin_session()
        assert engine.set_scene_load_provider(lambda *_: None)
        initial = engine.load_initial_scene(key.identity)
        world = world_context(initial)
        assert world.transition_to(key.identity)
        engine.tick(0)

        assert connector.attach_editor_to_scene(
            key, restore_state=False, transfer_camera_state=True, update_editor_scene_name=False,
        )
        view.attach.assert_called_once()
        view.scene = view.attach.call_args.args[0]
        assert view.scene.equal(initial)
        assert view.attach.call_args.kwargs == {"restore_state": False, "transfer_camera_state": True}
        unrelated = manager.create_scene(SceneKey("Other", SceneRole.RUNTIME))
        assert manager.close_scene(unrelated)
        view.detach.assert_not_called()

        assert world.replace_scene(key.identity, key.identity)
        engine.tick(0)
        view.detach.assert_called_once_with(save_state=False)
        assert not initial.is_alive()
        assert manager.get_scene(key).equal(world.primary_scene)
    finally:
        manager.set_on_before_scene_close(None)
        assert engine.shutdown()


def test_explicit_detach_forwards_save_policy():
    view = Mock(spec=EditorSceneAttachment)
    connector = EditorGameModeConnector(None, view)
    assert connector.detach_editor_from_scene(save_state=True, clear_editor_scene_name=False)
    view.detach.assert_called_once_with(save_state=True)

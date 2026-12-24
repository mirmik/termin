"""Editor-presentation adapter used by GameModeModel."""

from __future__ import annotations

from termin.engine import SceneRole


class EditorGameModeConnector:
    def __init__(self, scene_manager, session) -> None:
        self._scene_manager = scene_manager
        self._session = session

    def before_scene_close(self, key) -> None:
        # A restart retires the displayed runtime instance inside the engine
        # tick, before the next editor poll can present the new primary.
        attached = self._session.scene
        if key.role == SceneRole.RUNTIME and attached is not None and attached.equal(self._scene_manager.get_scene(key)):
            self._session.detach(save_state=False)

    def attach_editor_to_scene(
        self,
        scene_key,
        *,
        restore_state: bool,
        transfer_camera_state: bool,
        update_editor_scene_name: bool,
    ) -> bool:
        del update_editor_scene_name
        scene = self._scene_manager.get_scene(scene_key)
        if scene is None:
            raise ValueError(f"scene '{scene_key.identity}' does not exist")
        self._session.attach(
            scene,
            restore_state=restore_state,
            transfer_camera_state=transfer_camera_state,
        )
        return True

    def detach_editor_from_scene(
        self,
        *,
        save_state: bool,
        clear_editor_scene_name: bool,
    ) -> bool:
        del clear_editor_scene_name
        self._session.detach(save_state=save_state)
        return True


__all__ = ["EditorGameModeConnector"]

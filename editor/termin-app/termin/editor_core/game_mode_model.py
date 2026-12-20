"""Editor Play/Stop/Pause composition over EngineCore RuntimeSession."""

from __future__ import annotations

from collections.abc import Callable

from termin.base import log
from termin.editor_core.signal import Signal
from termin.engine import SceneKey, SceneRole, SceneTransitionState


def _authoring_key(identity: str) -> SceneKey:
    return SceneKey(identity, SceneRole.AUTHORING)


def _runtime_key(identity: str) -> SceneKey:
    return SceneKey(identity, SceneRole.RUNTIME)


class _GameModeSession:
    def __init__(
        self,
        *,
        editor_scene_key: SceneKey,
        editor_mode,
        context,
        saved_tree_expanded_uuids: list[str] | None,
    ) -> None:
        self.editor_scene_key = editor_scene_key
        self.editor_mode = editor_mode
        self.context = context
        self.stop_requested = False
        self.primary_scene = None
        self.saved_tree_expanded_uuids = saved_tree_expanded_uuids


class GameModeModel:
    """Own editor composition around one EngineCore world run.

    EngineCore owns the runtime copy and scenes loaded for the session.
    The editor presents the committed primary and restores authoring on Stop.
    """

    def __init__(
        self,
        engine,
        editor_connector,
        render_scene_session,
        get_editor_scene_name: Callable[[], str | None],
        get_project_path: Callable[[], str | None] | None = None,
        scene_tree_controller=None,
        prepare_code_for_play: Callable[[], bool] | None = None,
        create_controller_for_play: Callable[[], object | None] | None = None,
    ) -> None:
        self._engine = engine
        self._scene_manager = engine.scene_manager
        self._editor_connector = editor_connector
        self._render_scene_session = render_scene_session
        self._get_editor_scene_name = get_editor_scene_name
        self._get_project_path = get_project_path or (lambda: None)
        self._scene_tree_controller = scene_tree_controller
        self._prepare_code_for_play = prepare_code_for_play or (lambda: True)
        self._create_controller_for_play = create_controller_for_play or (lambda: None)

        self._game_session: _GameModeSession | None = None
        self._transitioning = False

        self.state_changed = Signal()
        self.mode_entered = Signal()

    @property
    def game_scene_name(self) -> str | None:
        session = self._game_session
        if session is None:
            return None
        if session.primary_scene is None:
            return session.editor_scene_key.identity
        key = self._scene_manager.key_of(session.primary_scene)
        if key is None:
            log.error("[GameModeModel] Presented gameplay scene is not registered")
            return None
        return key.identity

    @property
    def is_game_mode(self) -> bool:
        return self._game_session is not None

    @property
    def is_game_ready(self) -> bool:
        session = self._game_session
        if session is None or session.primary_scene is None:
            return False
        primary = session.context.primary_scene
        return primary is not None and primary.equal(session.primary_scene)

    @property
    def is_game_paused(self) -> bool:
        session = self._game_session
        if session is None:
            return False
        primary = session.context.primary_scene
        if primary is None:
            return False
        from termin.engine import scene as engine_scene

        primary_key = self._scene_manager.key_of(primary)
        if primary_key is None:
            log.error("[GameModeModel] Primary scene is not registered")
            return False
        return self._scene_manager.get_mode(primary_key) == engine_scene.SceneMode.STOP

    def toggle_game_mode(self) -> None:
        self.set_game_mode(not self.is_game_mode)

    def set_game_mode(self, enabled: bool) -> bool:
        """Request the desired Play session state and report whether it was accepted."""
        if self._transitioning:
            log.error("[GameModeModel] Reentrant Play/Stop transition rejected")
            return False
        if self.is_game_mode == enabled:
            return True
        self._transitioning = True
        try:
            if enabled:
                self._start_game_mode()
            else:
                self._stop_game_mode()
            return self.is_game_mode == enabled
        finally:
            self._transitioning = False

    def toggle_pause(self) -> None:
        if self._game_session is not None and not self._transitioning:
            self.set_pause(not self.is_game_paused)

    def set_pause(self, paused: bool) -> bool:
        """Pause or resume the committed gameplay scene."""
        session = self._game_session
        if self._transitioning or session is None:
            log.error("[GameModeModel] Pause/Resume requires an active Play session")
            return False
        primary = session.context.primary_scene
        if primary is None:
            log.error("[GameModeModel] Cannot pause before the primary scene is active")
            return False
        from termin.engine import scene as engine_scene

        primary_key = self._scene_manager.key_of(primary)
        if primary_key is None:
            log.error("[GameModeModel] Cannot pause an unregistered primary scene")
            return False
        next_mode = engine_scene.SceneMode.STOP if paused else engine_scene.SceneMode.PLAY
        if self._scene_manager.get_mode(primary_key) == next_mode:
            return True
        if not self._scene_manager.set_mode(primary_key, next_mode):
            return False
        self.state_changed.emit(self)
        return self._scene_manager.get_mode(primary_key) == next_mode

    def request_stop_play(self) -> bool:
        """Queue Stop on this Play session so input callbacks can finish safely."""
        if self._game_session is None or self._transitioning:
            return False
        self._game_session.stop_requested = True
        return True

    def refresh_primary_scene(self) -> None:
        """Observe an EngineCore commit and update editor-owned presentation."""
        session = self._game_session
        if session is None or self._transitioning:
            return
        if session.stop_requested:
            session.stop_requested = False
            self.set_game_mode(False)
            return
        primary = session.context.primary_scene
        if primary is None:
            # The authoring view was detached before the first safe point.
            # Keep waiting during preparation, but restore it on terminal failure.
            status = session.context.scene_load_status
            if session.primary_scene is None and status.transition in (
                SceneTransitionState.FAILED, SceneTransitionState.CANCELLED
            ):
                reason = status.error or status.transition.name
                log.error(f"[GameModeModel] Cannot activate '{status.identity}': {reason}")
                self.set_game_mode(False)
            return
        if session.primary_scene is not None and primary.equal(session.primary_scene):
            return

        try:
            self._render_scene_session.reconcile_attached_scene(primary)
        except Exception:
            log.exception(
                "[GameModeModel] Failed to reconcile editor rendering for "
                f"primary scene '{primary.name}'"
            )
        try:
            primary_key = self._scene_manager.key_of(primary)
            if primary_key is None:
                raise RuntimeError("committed primary scene is not registered")
            self._attach_editor(
                primary_key,
                restore_state=False,
                transfer_camera_state=True,
                update_editor_scene_name=False,
            )
        except Exception:
            log.exception(
                "[GameModeModel] Failed to present committed primary scene "
                f"'{primary.name}' in the editor"
            )

        session.primary_scene = primary
        self.state_changed.emit(self)
        self.mode_entered.emit(
            True,
            primary,
            session.saved_tree_expanded_uuids,
        )

    def _start_game_mode(self) -> None:
        if self.is_game_mode:
            return
        editor_scene_name = self._get_editor_scene_name()
        if editor_scene_name is None:
            return

        try:
            code_ready = self._prepare_code_for_play()
        except Exception:
            log.exception("[GameModeModel] Code preparation before Play failed")
            return
        if not code_ready:
            log.error("[GameModeModel] Play blocked because code update failed")
            return

        editor_scene_key = _authoring_key(editor_scene_name)
        editor_scene = self._scene_manager.get_scene(editor_scene_key)
        if editor_scene is None:
            log.error(
                f"[GameModeModel] Play blocked because editor scene "
                f"'{editor_scene_name}' is missing"
            )
            return

        editor_mode = self._scene_manager.get_mode(editor_scene_key)
        runtime_scene_key = _runtime_key(editor_scene_name)
        try:
            controller = self._create_controller_for_play()
        except Exception:
            log.exception("[GameModeModel] Failed to create the selected WorldController")
            return
        if not self._engine.begin_session(controller):
            log.error("[GameModeModel] EngineCore refused to begin RuntimeSession")
            return

        editor_render_detached = False
        try:
            from termin.engine import require_world_context
            from termin.engine import scene as engine_scene
            from termin.project_modules.runtime_scene import (
                copy_initial_scene,
                install_project_scene_provider,
            )

            project_path = self._get_project_path()
            provider = install_project_scene_provider(self._engine, project_path) if project_path else None

            saved_tree_expanded_uuids = None
            if self._scene_tree_controller is not None:
                saved_tree_expanded_uuids = self._scene_tree_controller.get_expanded_entity_uuids()

            self._render_scene_session.sync_scene_render_state(editor_scene_key)
            runtime_scene = copy_initial_scene(
                self._engine, editor_scene, runtime_scene_key.identity, provider=provider,
            )
            if runtime_scene is None:
                raise RuntimeError(f"failed to copy editor scene '{editor_scene_name}'")

            self._render_scene_session.detach(editor_scene_key, save_state=False)
            editor_render_detached = True
            context = require_world_context(runtime_scene, "Editor Play")
            if not context.transition_to(runtime_scene_key.identity):
                raise RuntimeError(f"failed to request primary scene '{editor_scene_name}'")
            if not self._scene_manager.set_mode(editor_scene_key, engine_scene.SceneMode.INACTIVE):
                raise RuntimeError(f"failed to deactivate editor scene '{editor_scene_name}'")
        except Exception:
            log.exception("[GameModeModel] Play setup failed; restoring editor state")
            if editor_render_detached:
                try:
                    self._render_scene_session.attach(editor_scene_key)
                except Exception:
                    log.exception("[GameModeModel] Failed to restore editor render attachment")
            try:
                self._scene_manager.set_mode(editor_scene_key, editor_mode)
            except Exception:
                log.exception("[GameModeModel] Failed to restore editor scene mode")
            if not self._engine.end_session():
                log.error("[GameModeModel] RuntimeSession cleanup reported a failure")
            return

        self._game_session = _GameModeSession(
            editor_scene_key=editor_scene_key,
            editor_mode=editor_mode,
            context=context,
            saved_tree_expanded_uuids=saved_tree_expanded_uuids,
        )
        self.state_changed.emit(self)

    def _stop_game_mode(self) -> None:
        session = self._game_session
        if session is None:
            return
        editor_scene_key = session.editor_scene_key
        editor_scene = self._scene_manager.get_scene(editor_scene_key)
        if editor_scene is None:
            log.error(
                f"[GameModeModel] Stop blocked because editor scene "
                f"'{editor_scene_key.identity}' is missing"
            )
            return

        editor_presented = False
        editor_render_attached = False
        try:
            self._attach_editor(
                editor_scene_key,
                restore_state=True,
                transfer_camera_state=False,
                update_editor_scene_name=True,
            )
            editor_presented = True
            self._render_scene_session.attach(editor_scene_key)
            editor_render_attached = True
            ended_cleanly = self._engine.end_session()
            if self._engine.has_runtime_session:
                raise RuntimeError("EngineCore refused to end RuntimeSession")
        except Exception:
            log.exception("[GameModeModel] Stop failed; restoring gameplay presentation")
            if editor_render_attached:
                try:
                    self._render_scene_session.detach(
                        editor_scene_key,
                        save_state=False,
                    )
                except Exception:
                    log.exception("[GameModeModel] Failed to remove partial editor render restore")
            if editor_presented and session.primary_scene is not None:
                try:
                    self._attach_editor(
                        self._require_scene_key(session.primary_scene),
                        restore_state=False,
                        transfer_camera_state=True,
                        update_editor_scene_name=False,
                    )
                except Exception:
                    log.exception("[GameModeModel] Failed to restore gameplay editor presentation")
            return

        if not ended_cleanly:
            log.error("[GameModeModel] RuntimeSession ended with lifecycle failures")

        try:
            self._render_scene_session.reconcile_attached_scene(editor_scene)
        except Exception:
            log.exception("[GameModeModel] Failed to reconcile editor rendering after Stop")

        self._scene_manager.set_mode(editor_scene_key, session.editor_mode)

        self._game_session = None
        self.state_changed.emit(self)
        self.mode_entered.emit(
            False,
            editor_scene,
            session.saved_tree_expanded_uuids,
        )

    def _attach_editor(
        self,
        scene_key: SceneKey,
        *,
        restore_state: bool,
        transfer_camera_state: bool,
        update_editor_scene_name: bool,
    ) -> None:
        result = self._editor_connector.attach_editor_to_scene(
            scene_key,
            restore_state=restore_state,
            transfer_camera_state=transfer_camera_state,
            update_editor_scene_name=update_editor_scene_name,
        )
        if result is False:
            raise RuntimeError(f"failed to attach editor to scene '{scene_key.identity}'")

    def _require_scene_key(self, scene) -> SceneKey:
        key = self._scene_manager.key_of(scene)
        if key is None:
            raise RuntimeError(f"scene '{scene.name}' is not registered")
        return key

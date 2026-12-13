"""Editor Play/Stop/Pause composition over EngineCore RuntimeSession."""

from __future__ import annotations

from collections.abc import Callable

from termin.base import log
from termin.editor_core.signal import Signal
from termin.engine import SceneKey, SceneRole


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
        runtime_scene,
        context,
        preexisting_runtime_handles: frozenset[tuple[int, int]],
        saved_tree_expanded_uuids: list[str] | None,
    ) -> None:
        self.editor_scene_key = editor_scene_key
        self.editor_mode = editor_mode
        self.runtime_scene = runtime_scene
        self.context = context
        self.stop_requested = False
        self.primary_scene = None
        self.preexisting_runtime_handles = preexisting_runtime_handles
        self.saved_tree_expanded_uuids = saved_tree_expanded_uuids


class GameModeModel:
    """Own editor composition around one EngineCore world run.

    EngineCore/RuntimeSession own the gameplay primary association and render
    transaction. This model owns runtime scenes created during the Play session
    and the editor presentation that observes the committed primary scene.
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
        scene = session.primary_scene or session.runtime_scene
        key = self._scene_manager.key_of(scene)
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

        preexisting_runtime_handles = frozenset(
            self._scene_handle_identity(entry.scene)
            for entry in self._scene_manager.scene_entries()
            if entry.key.role == SceneRole.RUNTIME
        )

        try:
            controller = self._create_controller_for_play()
        except Exception:
            log.exception("[GameModeModel] Failed to create the selected WorldController")
            return
        if not self._engine.begin_session(controller):
            log.error("[GameModeModel] EngineCore refused to begin RuntimeSession")
            return
        self._scene_manager.set_scene_elevator(self._elevate_runtime_scene)

        from termin.engine import require_world_context
        from termin.engine import scene as engine_scene

        saved_tree_expanded_uuids = None
        if self._scene_tree_controller is not None:
            saved_tree_expanded_uuids = self._scene_tree_controller.get_expanded_entity_uuids()

        editor_mode = self._scene_manager.get_mode(editor_scene_key)
        runtime_scene_key = _runtime_key(editor_scene_name)
        runtime_scene = None
        runtime_bound = False
        editor_render_detached = False
        try:
            self._render_scene_session.sync_scene_render_state(editor_scene_key)
            runtime_scene = self._scene_manager.copy_scene(
                editor_scene_key,
                runtime_scene_key,
                preserve_source_path=True,
            )
            if runtime_scene is None:
                raise RuntimeError(f"failed to copy editor scene '{editor_scene_name}'")
            if runtime_scene.source_path:
                from termin.player.bake_lighting import apply_baked_lighting

                apply_baked_lighting(runtime_scene, runtime_scene.source_path)
            if not self._engine.bind_runtime_scene(runtime_scene):
                raise RuntimeError(f"failed to bind runtime scene '{editor_scene_name}'")
            runtime_bound = True

            self._render_scene_session.detach(editor_scene_key, save_state=False)
            editor_render_detached = True
            context = require_world_context(runtime_scene, "Editor Play")
            if not context.transition_to(runtime_scene_key.identity):
                raise RuntimeError(f"failed to request primary scene '{editor_scene_name}'")
            self._scene_manager.set_mode(
                editor_scene_key,
                engine_scene.SceneMode.INACTIVE,
            )
        except Exception:
            log.exception("[GameModeModel] Play setup failed; restoring editor state")
            if runtime_bound and runtime_scene is not None:
                if not self._engine.unbind_runtime_scene(runtime_scene):
                    log.error("[GameModeModel] Failed to unbind rejected runtime copy")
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
            if not self._engine.has_runtime_session:
                self._scene_manager.set_scene_elevator(None)
                self._close_play_owned_runtime_scenes(preexisting_runtime_handles)
            return

        self._game_session = _GameModeSession(
            editor_scene_key=editor_scene_key,
            editor_mode=editor_mode,
            runtime_scene=runtime_scene,
            context=context,
            preexisting_runtime_handles=preexisting_runtime_handles,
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
        except Exception:
            log.exception("[GameModeModel] Stop could not release editor presentation")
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

        ended_cleanly = self._engine.end_session()
        if self._engine.has_runtime_session:
            log.error("[GameModeModel] EngineCore refused to end RuntimeSession")
            try:
                self._render_scene_session.detach(
                    editor_scene_key,
                    save_state=False,
                )
            except Exception:
                log.exception(
                    "[GameModeModel] Failed to undo editor render restore after rejected Stop"
                )
            return
        self._scene_manager.set_scene_elevator(None)
        if not ended_cleanly:
            log.error("[GameModeModel] RuntimeSession ended with lifecycle failures")

        try:
            self._render_scene_session.reconcile_attached_scene(editor_scene)
        except Exception:
            log.exception("[GameModeModel] Failed to reconcile editor rendering after Stop")

        self._close_play_owned_runtime_scenes(session.preexisting_runtime_handles)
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

    def _close_play_owned_runtime_scenes(
        self,
        preexisting_runtime_handles: frozenset[tuple[int, int]],
    ) -> None:
        for entry in self._scene_manager.scene_entries():
            if entry.key.role != SceneRole.RUNTIME:
                continue
            if self._scene_handle_identity(entry.scene) in preexisting_runtime_handles:
                continue
            if not self._scene_manager.close_scene(entry.key):
                log.error(
                    "[GameModeModel] Failed to close Play-owned runtime scene "
                    f"'{entry.key.identity}'"
                )

    def _elevate_runtime_scene(self, key: SceneKey) -> bool:
        if key.role != SceneRole.RUNTIME:
            log.error(
                f"[GameModeModel] Refusing to elevate non-runtime scene '{key.identity}'"
            )
            return False
        project_path = self._get_project_path()
        if not project_path:
            log.error(
                f"[GameModeModel] Cannot elevate runtime scene '{key.identity}' "
                "without an open project"
            )
            return False

        from pathlib import Path

        from termin.engine import default_scene_extensions
        from termin.glb_adapters.scene_animation_repair import repair_glb_animation_player_clip_refs
        from termin.project.scene_paths import project_scene_identity
        from termin.project_modules.runtime import upgrade_scene_unknown_components
        from termin.scene.scene_file import read_scene_data

        scene_path = Path(project_path) / key.identity
        scene = None
        try:
            canonical_identity = project_scene_identity(project_path, scene_path)
            if canonical_identity != key.identity:
                raise ValueError(
                    f"requested identity resolves as '{canonical_identity}'"
                )
            scene_data = read_scene_data(scene_path)
            repair_glb_animation_player_clip_refs(scene_data)

            scene = self._scene_manager.create_scene(
                key,
                default_scene_extensions(),
            )
            if scene is None:
                raise RuntimeError("SceneManager refused runtime scene creation")
            scene.uuid = scene_data.get("uuid", "")
            scene.source_path = str(scene_path.resolve())
            scene.load_from_data(scene_data, context=None, update_settings=True)
            upgrade_scene_unknown_components(scene)
            from termin.player.bake_lighting import apply_baked_lighting

            apply_baked_lighting(scene, scene_path)
            log.info(f"[GameModeModel] Elevated runtime scene '{key.identity}'")
            return True
        except Exception:
            log.exception(
                f"[GameModeModel] Failed to elevate runtime scene '{key.identity}'"
            )
            if scene is not None and scene.is_alive():
                if not self._scene_manager.close_scene(key):
                    log.error(
                        f"[GameModeModel] Failed to close rejected runtime scene "
                        f"'{key.identity}'"
                    )
            return False

    @staticmethod
    def _scene_handle_identity(scene) -> tuple[int, int]:
        handle = scene.scene_handle()
        return handle.index, handle.generation

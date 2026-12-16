"""Toolkit-neutral scene file actions for editor frontends."""

from __future__ import annotations

from contextlib import contextmanager, nullcontext
from pathlib import Path
import threading
import time
from typing import Callable
from uuid import uuid4

from termin.base import log
from termin.editor_core.dialog_service import DialogService
from termin.editor_core.editor_state_io import EditorStateIO
from termin.engine import (
    SceneKey,
    SceneRole,
    create_scene_with_extensions,
    default_scene_extensions,
    scene as engine_scene,
)
from termin.prefab.scene_layers import PrefabLookup
from termin.project.scene_paths import (
    project_scene_identity,
    scene_display_label,
    scene_editor_state_path,
)
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.scene_override_review import OverrideReview
from termin.editor_core.scene_projection import ProjectionReview
from termin.editor_core.scene_transfer_review import SceneTransferReview
from termin.editor_core.undo_stack import UndoCommand

SceneMode = engine_scene.SceneMode
SceneSaveCompletion = Callable[[bool], None]


def _authoring_key(identity: str) -> SceneKey:
    return SceneKey(identity, SceneRole.AUTHORING)


class _SceneLoadTrace:
    def __init__(self, path: str) -> None:
        self.path = path
        self.thread_id = threading.get_ident()
        self.started_at = time.perf_counter()
        log.info(
            f"[SceneLoad] begin path='{self.path}' thread={self.thread_id}"
        )

    @contextmanager
    def stage(self, name: str):
        stage_started_at = time.perf_counter()
        log.info(
            f"[SceneLoad] stage-begin stage={name} "
            f"elapsed_ms={self._elapsed_ms():.3f} path='{self.path}' "
            f"thread={self.thread_id}"
        )
        try:
            yield
        except Exception:
            log.error(
                f"[SceneLoad] stage-failed stage={name} "
                f"duration_ms={(time.perf_counter() - stage_started_at) * 1000.0:.3f} "
                f"elapsed_ms={self._elapsed_ms():.3f} path='{self.path}' "
                f"thread={self.thread_id}"
            )
            raise
        log.info(
            f"[SceneLoad] stage-end stage={name} "
            f"duration_ms={(time.perf_counter() - stage_started_at) * 1000.0:.3f} "
            f"elapsed_ms={self._elapsed_ms():.3f} path='{self.path}' "
            f"thread={self.thread_id}"
        )

    def complete(self) -> None:
        log.info(
            f"[SceneLoad] complete elapsed_ms={self._elapsed_ms():.3f} "
            f"path='{self.path}' thread={self.thread_id}"
        )

    def _elapsed_ms(self) -> float:
        return (time.perf_counter() - self.started_at) * 1000.0


class SceneFileController:
    def __init__(
        self,
        *,
        scene_manager,
        get_dialog_service: Callable[[], DialogService | None],
        get_editor_scene_name: Callable[[], str | None],
        set_editor_scene_name: Callable[[str | None], None],
        get_scene: Callable[[], object | None],
        get_project_path: Callable[[], str | None],
        get_editor_state_io: Callable[[], EditorStateIO | None],
        prepare_scene_for_save: Callable[[str], bool | None],
        has_editor_attachment: Callable[[], bool],
        detach_editor_from_scene: Callable[..., bool],
        detach_scene_from_render: Callable[..., bool],
        attach_editor_to_scene: Callable[..., bool],
        attach_scene_to_render: Callable[[str], bool],
        get_scene_tree_controller: Callable[[], object | None],
        get_inspector_controller: Callable[[], object | None],
        observe_scene_events: Callable[[object | None], None],
        on_rendering_changed: Callable[[], None],
        request_viewport_update: Callable[[], None],
        update_window_title: Callable[[], None],
        push_undo_command: Callable[[UndoCommand], None],
        get_prefab_by_uuid: PrefabLookup | None = None,
    ) -> None:
        self._editing: SceneEditingSession | None = None
        self._scene_manager = scene_manager
        self._get_dialog_service = get_dialog_service
        self._get_editor_scene_name = get_editor_scene_name
        self._set_editor_scene_name = set_editor_scene_name
        self._get_scene = get_scene
        self._get_project_path = get_project_path
        self._get_editor_state_io = get_editor_state_io
        self._prepare_scene_for_save = prepare_scene_for_save
        self._has_editor_attachment = has_editor_attachment
        self._detach_editor_from_scene = detach_editor_from_scene
        self._detach_scene_from_render = detach_scene_from_render
        self._attach_editor_to_scene = attach_editor_to_scene
        self._attach_scene_to_render = attach_scene_to_render
        self._get_scene_tree_controller = get_scene_tree_controller
        self._get_inspector_controller = get_inspector_controller
        self._observe_scene_events = observe_scene_events
        self._on_rendering_changed = on_rendering_changed
        self._request_viewport_update = request_viewport_update
        self._update_window_title = update_window_title
        self._push_undo_command = push_undo_command
        self._get_prefab_by_uuid = get_prefab_by_uuid

    @property
    def editing(self) -> SceneEditingSession | None:
        return self.editing_for(self._get_scene())

    def editing_for(self, scene) -> SceneEditingSession | None:
        # Scene models bind before the viewport announces the new active scene.
        session = self._editing
        if session is None or scene is None or not session.scene.is_alive():
            return None
        return session if session.scene.equal(scene) else None

    def _error(self, title: str, message: str) -> None:
        log.error(f"{title}: {message}")
        dialogs = self._get_dialog_service()
        if dialogs is not None:
            dialogs.show_error(title, message)

    def create_derived_scene(self) -> None:
        dialogs = self._get_dialog_service()
        if dialogs is None:
            log.error("Create Derived Scene requested without a dialog service")
            return
        def choose_path(choice):
            if choice == "Continue":
                dialogs.show_save_file(
                    title="Create Derived Scene",
                    directory=self._get_project_path() or str(Path.home()),
                    filter_string="Scene Files (*.scene)",
                    on_result=lambda path: self.create_derived_scene_to_file(path) if path else None,
                )

        dialogs.show_choice(
            "Create Derived Scene",
            "Use the last saved file as the base and open the new scene? Save any changes first.",
            ["Continue", "Cancel"], choose_path, default="Continue", cancel="Cancel",
        )

    def create_derived_scene_to_file(self, path: str) -> bool:
        location = self._resolve_scene_location(path)
        if location is None:
            return False
        root, identity = location
        name = self._get_editor_scene_name()
        source = self._scene_manager.get_scene_path(_authoring_key(name)) if name else None
        try:
            if not source or not Path(source).is_file():
                raise ValueError("Save the base scene with a persistent UUID first.")
            editing = self.editing
            if editing is not None:
                editing.check_projection()
                if editing.dirty:
                    raise ValueError("Save changes to the current layer before creating a derived scene.")
            chain = read_scene_chain(root, source)
            document = new_derived_document(root, identity, chain[-1])
            # Validate the base before publishing a file that cannot be opened.
            SceneEditingSession((*chain, document), get_prefab_by_uuid=self._get_prefab_by_uuid).project()
            write_scene_document(document)
        except Exception as error:
            self._error("Cannot create derived scene", str(error))
            return False
        return self.load_scene_from_file(str(document.path), preserve_view=True)

    def show_unapplied_overrides(self) -> None:
        dialogs = self._get_dialog_service()
        if dialogs is None:
            log.error("Unapplied Overrides requested without a dialog service")
            return

        OverrideReview(self, dialogs, self._push_review_command).show()

    def show_transfer_to_generator(self) -> None:
        dialogs = self._get_dialog_service()
        if dialogs is None:
            log.error("Transfer to Generator requested without a dialog service")
            return
        project_path = self._get_project_path()
        if not project_path:
            self._error("Transfer to Generator", "Open a project first.")
            return
        SceneTransferReview(self, dialogs, Path(project_path), self._push_review_command).show()

    def _push_review_command(self, command: UndoCommand) -> None:
        self._push_undo_command(command)
        inspector = self._get_inspector_controller()
        if inspector is not None:
            inspector.refresh()
        self._request_viewport_update()

    def refresh_base(self) -> bool:
        session = self.editing
        if session is None:
            self._error("Reload Base", "Open a derived scene first.")
            return False
        return self.load_scene_from_file(str(session.document.path), refreshing=session)

    def flush_prefab_reloads(self) -> bool:
        # During Play or prefab isolation, the authoring scene is still registered.
        # Publish only once the editor and renderer are attached to it again.
        session = self.editing
        if session is None:
            return False
        try:
            staged = session.stage_prefab_reloads()
        except Exception as error:
            self._error("Cannot update scene prefabs", str(error))
            return False
        if staged is None:
            return True
        return self.load_scene_from_file(str(staged.document.path), reprojecting=staged, preserve_view=True)

    def request_refresh_base(self, on_complete: SceneSaveCompletion) -> None:
        session = self.editing
        try:
            review = session.review_projection() if session is not None else None
        except Exception as error:
            self._error("Cannot review scene changes", str(error))
            on_complete(False)
            return
        if review is None:
            on_complete(self.refresh_base())
        else:
            self._show_review(session, review, on_complete, save_path=None)

    def new_scene(self) -> None:
        dialogs = self._get_dialog_service()
        if dialogs is None:
            self.do_new_scene()
            return
        dialogs.show_choice(
            "New Scene",
            "Create a new scene?\n\nThis will remove all entities and resources.",
            ["Yes", "No"],
            lambda result: self.do_new_scene() if result == "Yes" else None,
            default="Yes",
            cancel="No",
        )

    def do_new_scene(self) -> None:
        old_scene_name = self._get_editor_scene_name()
        if old_scene_name and self._scene_manager.has_scene(_authoring_key(old_scene_name)):
            self._detach_editor_from_scene(save_state=True, clear_editor_scene_name=False)
            self._detach_scene_from_render(old_scene_name, save_state=True)
            self._scene_manager.close_scene(_authoring_key(old_scene_name))

        self._editing = None
        scene_name = "untitled"
        self._set_editor_scene_name(scene_name)
        scene_key = _authoring_key(scene_name)
        self._scene_manager.create_scene(scene_key, default_scene_extensions())
        self._scene_manager.set_mode(scene_key, SceneMode.STOP)
        if self._has_editor_attachment():
            self._attach_editor_to_scene(scene_key, restore_state=False)
            self._attach_scene_to_render(scene_name)
        self._sync_scene_tree()
        self._observe_scene_events(self._get_scene())
        self._update_window_title()

    def save_scene(
        self,
        on_complete: SceneSaveCompletion | None = None,
    ) -> None:
        scene_name = self._get_editor_scene_name()
        scene_path = self._scene_manager.get_scene_path(_authoring_key(scene_name)) if scene_name else None
        if scene_path is not None:
            self._request_save(scene_path, on_complete)
        else:
            self.save_scene_as(on_complete)

    def save_scene_as(
        self,
        on_complete: SceneSaveCompletion | None = None,
    ) -> None:
        dialogs = self._get_dialog_service()
        if dialogs is None:
            log.error("Save Scene As requested without a dialog service")
            if on_complete is not None:
                on_complete(False)
            return
        project_path = self._get_project_path()
        directory = project_path or str(Path.home())

        def handle_result(path: str | None) -> None:
            if path:
                self._request_save(path, on_complete)
            elif on_complete is not None:
                on_complete(False)

        dialogs.show_save_file(
            title="Save Scene As",
            directory=directory,
            filter_string="Scene Files (*.scene);;All Files (*)",
            on_result=handle_result,
        )

    def load_scene(self) -> None:
        dialogs = self._get_dialog_service()
        if dialogs is None:
            log.error("Load Scene requested without a dialog service")
            return
        project_path = self._get_project_path()
        directory = project_path or str(Path.home())
        dialogs.show_open_file(
            title="Load Scene",
            directory=directory,
            filter_string="Scene Files (*.scene);;All Files (*)",
            on_result=lambda path: self.load_scene_from_file(path) if path else None,
        )

    def close_scene(self) -> None:
        self._editing = None
        scene_name = self._get_editor_scene_name()
        if scene_name:
            scene_key = _authoring_key(scene_name)
            self._scene_manager.close_scene(scene_key)
            self._scene_manager.create_scene(scene_key, default_scene_extensions())
            self._scene_manager.set_mode(scene_key, SceneMode.STOP)
        self._sync_scene_tree()
        self._observe_scene_events(self._get_scene())
        self._update_window_title()

    def _request_save(self, path: str, on_complete: SceneSaveCompletion | None) -> None:
        result = self._try_save(path)
        if isinstance(result, ProjectionReview):
            self._show_review(self.editing, result, on_complete, save_path=path)
        elif on_complete is not None:
            on_complete(result)

    def _show_review(
        self, session: SceneEditingSession, review: ProjectionReview, on_complete: SceneSaveCompletion | None,
        *, save_path: str | None,
    ) -> None:
        def finish(ok: bool) -> None:
            if on_complete is not None:
                on_complete(ok)

        dialogs = self._get_dialog_service()
        if dialogs is None:
            log.error(f"Cannot review unrecorded scene changes:\n{review.details}")
            finish(False)
            return

        if review.unsupported:
            choices = ["Keep Fields Only"] if review.edits else []
            message = (
                "Some changes cannot be recorded. Continuing rebuilds the scene and clears Undo history. "
                "Your existing overrides are kept."
            )
            if choices:
                message += " Keep Fields Only records the supported fields and discards all other unrecorded changes."
        else:
            choices = ["Record Changes"]
            message = (
                "Record these changes before reloading the base, or discard them. Reloading clears Undo history."
                if save_path is None else
                "Record these changes as one command, or restore the values from the open document."
            )
        choices.extend(["Discard All", "Cancel"])

        def resolve(choice: str | None) -> None:
            if choice not in choices or choice == "Cancel":
                finish(False)
                return
            try:
                if session is not self.editing:
                    raise ValueError("The active scene changed during review.")
                keep_fields = choice != "Discard All"
                if save_path is None:
                    # Reload once, keeping the open scene intact if the new base fails.
                    staged = session.reproject(review, keep_fields=keep_fields)
                    ok = self.load_scene_from_file(str(staged.document.path), refreshing=staged)
                else:
                    ok = self._resolve_for_save(session, review, keep_fields) and self.save_scene_to_file(save_path)
            except Exception as error:
                self._error("Cannot resolve scene changes", str(error))
                ok = False
            finish(ok)

        try:
            dialogs.show_review(
                title="Unrecorded Scene Changes", message=message, details=review.details,
                choices=choices, cancel="Cancel", on_result=resolve,
            )
        except Exception:
            log.exception("Failed to open the scene review dialog")
            finish(False)

    def _resolve_for_save(self, session: SceneEditingSession, review: ProjectionReview, keep_fields: bool) -> bool:
        if review.unsupported:
            staged = session.reproject(review, keep_fields=keep_fields)
            return self.load_scene_from_file(str(staged.document.path), reprojecting=staged, preserve_view=True)
        if keep_fields:
            self._push_undo_command(session.record_action(review))
            if session.layer is review.layer:
                return False
        else:
            session.discard_fields(review)
            self._sync_scene_tree()
        inspector = self._get_inspector_controller()
        if inspector is not None:
            inspector.refresh()
        self._request_viewport_update()
        return True

    def save_scene_to_file(self, path: str) -> bool:
        result = self._try_save(path)
        if isinstance(result, ProjectionReview):
            self._error("Failed to save derived scene", f"Unrecorded scene changes:\n{result.details}")
            return False
        return result

    def _try_save(self, path: str) -> bool | ProjectionReview:
        if not path:
            return False
        location = self._resolve_scene_location(path)
        if location is None:
            return False
        project_root, target_identity = location
        path = str(project_root / target_identity)
        scene_identity = self._get_editor_scene_name()
        if scene_identity is None:
            log.error("Failed to save scene: no editor scene is active")
            return False
        source_key = _authoring_key(scene_identity)
        target_key = _authoring_key(target_identity)
        if target_key != source_key and self._scene_manager.has_scene(target_key):
            log.error(
                "Failed to save scene: destination identity is already open: "
                f"'{target_identity}'"
            )
            return False

        editing = self.editing
        rekeyed = False
        scene_saved = False
        old_path = self._scene_manager.get_scene_path(source_key)
        try:
            prepared = self._prepare_scene_for_save(scene_identity)
            if prepared is False:
                raise RuntimeError(
                    f"Failed to synchronize scene state before saving '{scene_identity}'"
                )
            if editing is not None:
                if Path(path) in editing.ancestors:
                    raise ValueError("Cannot overwrite a base scene")
                review = editing.review_projection()
                if review is not None:
                    return review
            state_io = self._get_editor_state_io()
            state_path = scene_editor_state_path(project_root, target_identity)
            saving_state = state_io.stage_save(state_path) if state_io is not None else nullcontext()
            with saving_state:
                if target_key != source_key:
                    if not self._scene_manager.rekey_scene(source_key, target_key):
                        raise RuntimeError(
                            f"Failed to change scene identity from '{scene_identity}' "
                            f"to '{target_identity}'"
                        )
                    rekeyed = True
                    self._set_editor_scene_name(target_identity)
                if editing is not None:
                    if not self._scene_manager.set_scene_path(target_key, path):
                        raise RuntimeError(f"Failed to set path for '{target_identity}'")
                    editing.save(Path(path))
                elif self._scene_manager.save_scene(target_key, path) is False:
                    raise RuntimeError(f"Failed to serialize scene '{target_identity}'")
                scene_saved = True
        except Exception as e:
            if not scene_saved:
                if rekeyed:
                    if self._scene_manager.rekey_scene(target_key, source_key):
                        self._scene_manager.set_scene_path(source_key, old_path)
                        self._set_editor_scene_name(scene_identity)
                    else:
                        log.error(
                            "Failed to roll back scene identity after save failure: "
                            f"'{target_identity}' -> '{scene_identity}'"
                        )
                if editing is not None:
                    self._error("Failed to save derived scene", str(e))
                else:
                    log.error(f"Failed to save scene: {e}")
                return False
            log.error(f"Scene '{path}' was saved, but publishing editor state failed: {e}")

        scene = self._get_scene()
        if scene is not None:
            scene.name = scene_display_label(target_identity)
        from termin.project.settings import ProjectSettingsManager

        ProjectSettingsManager.instance().set_last_scene(path)
        log.info(f"Saved: {path}")
        self._update_window_title()
        return True

    def load_scene_from_file(
        self, path: str, *, refreshing: SceneEditingSession | None = None, preserve_view: bool = False,
        reprojecting: SceneEditingSession | None = None,
    ) -> bool:
        if not path:
            return False
        location = self._resolve_scene_location(path)
        if location is None:
            return False
        project_root, scene_identity = location
        path = str(project_root / scene_identity)
        trace = _SceneLoadTrace(path)
        stage = "parse"
        staged_scene = None
        try:
            scene_label = scene_display_label(scene_identity)
            with trace.stage("parse"):
                if reprojecting is not None:
                    document = reprojecting.document
                    if document.path != Path(path):
                        raise ValueError("The open document path changed during review.")
                else:
                    documents = read_scene_chain(project_root, path)
                    document = documents[-1]
                if refreshing is not None:
                    if refreshing.scene is not None:
                        refreshing.check_projection()
                    if refreshing.transfer_guard is not None:
                        refreshing.transfer_guard.verify(refreshing)
                    if document.data != refreshing.document.data:
                        raise ValueError("The edited layer changed on disk. Reload it separately.")
                file_data = document.data

            from termin.glb_adapters.scene_animation_repair import repair_glb_animation_player_clip_refs

            stage = "extract"
            with trace.stage(stage):
                editing = None
                if document.scene is None:
                    editing = reprojecting or SceneEditingSession(
                        documents, get_prefab_by_uuid=self._get_prefab_by_uuid,
                        layer=refreshing.layer if refreshing is not None else None,
                    )
                    scene_data = editing.project()
                    legacy_state = {}
                else:
                    scene_data = document.scene
                    legacy_state = EditorStateIO.take_legacy_state(file_data, scene_data)

            stage = "repair"
            with trace.stage(stage):
                repair_glb_animation_player_clip_refs(scene_data)

            stage = "staging-create"
            with trace.stage(stage):
                staged_scene = create_scene_with_extensions(
                    scene_label,
                    scene_data.get("uuid", ""),
                    default_scene_extensions(),
                )
                if staged_scene is None or not staged_scene.is_alive():
                    raise RuntimeError(f"Failed to create staging scene '{scene_identity}'")

            stage = "deserialize"
            with trace.stage(stage):
                staged_scene.load_from_data(
                    scene_data,
                    context=None,
                    update_settings=True,
                )

            stage = "editor-start"
            with trace.stage(stage):
                staged_scene.notify_editor_start()

            from termin.project_modules.runtime import upgrade_scene_unknown_components

            stage = "unknown-component-upgrade"
            with trace.stage(stage):
                upgrade_scene_unknown_components(staged_scene)

            stage = "baked-lighting"
            with trace.stage(stage):
                from termin.player.bake_lighting import apply_baked_lighting

                apply_baked_lighting(staged_scene, path)

            stage = "editor-state"
            with trace.stage(stage):
                # The viewport cannot store a selection that exists only in
                # the document tree, for example a suppressed prefab member.
                tree = self._get_scene_tree_controller() if refreshing is not None or reprojecting is not None else None
                selected = tree.snapshot().selected_id if tree is not None else None
                state_path = scene_editor_state_path(project_root, scene_identity)
                state_io = self._get_editor_state_io()
                if (refreshing is not None or preserve_view) and state_io is not None:
                    editor_data = state_io.collect()
                else:
                    editor_data = EditorStateIO.read(state_path)
                    if editor_data is None:
                        editor_data = legacy_state
                if editing is not None:
                    editing.attach(staged_scene, flush_prefabs=self.flush_prefab_reloads)
        except Exception as e:
            if staged_scene is not None:
                try:
                    staged_scene.destroy()
                except Exception as cleanup_error:
                    log.error(
                        f"Failed to destroy staging scene for '{path}': {cleanup_error}"
                    )
            message = f"Failed to load scene '{path}' during {stage}: {e}"
            self._error("Scene loading failed", message)
            return False

        try:
            with trace.stage("commit"):
                self._replace_scene(
                    scene_name=scene_identity,
                    path=path,
                    staged_scene=staged_scene,
                    editor_data=editor_data,
                    trace=trace,
                    editing=editing,
                )
            if selected and editing is not None and selected in editing.view.parents:
                try:
                    if tree.snapshot().selected_id != selected:
                        tree.select_id(selected)
                except Exception:
                    log.exception(f"Cannot restore selection {selected} after reloading '{path}'")
            trace.complete()
            return True
        except Exception as e:
            message = f"Failed to load scene '{path}' during commit: {e}"
            self._error("Scene activation failed", message)
            return False

    def _replace_scene(
        self,
        *,
        scene_name: str,
        path: str,
        staged_scene,
        editor_data,
        trace: _SceneLoadTrace,
        editing: SceneEditingSession | None,
    ) -> None:
        old_scene_name = self._get_editor_scene_name()
        if (
            self._scene_manager.has_scene(_authoring_key(scene_name))
            and scene_name != old_scene_name
        ):
            staged_scene.destroy()
            raise RuntimeError(
                f"Scene '{scene_name}' is already open and is not the active scene"
            )

        previous = self._editing
        keep_key = None
        if old_scene_name and self._scene_manager.has_scene(_authoring_key(old_scene_name)):
            with trace.stage("commit-detach-editor"):
                self._detach_editor_from_scene(
                    save_state=True,
                    clear_editor_scene_name=False,
                )
            with trace.stage("commit-detach-render"):
                self._detach_scene_from_render(old_scene_name, save_state=True)
            if editing is not None or previous is not None:
                # The old instance owns the undo stack. Keep it alive until the
                # new scene is registered and both editor and renderer are bound.
                keep_key = _authoring_key(old_scene_name)
            else:
                with trace.stage("commit-close-old-scene"):
                    self._scene_manager.close_scene(_authoring_key(old_scene_name))

        try:
            if keep_key is not None and old_scene_name == scene_name:
                reserved = _authoring_key(f"reloading/{uuid4()}.scene")
                if not self._scene_manager.rekey_scene(keep_key, reserved):
                    raise RuntimeError(f"Cannot reserve active scene '{scene_name}'")
                keep_key = reserved
            self._publish_scene(scene_name, path, staged_scene, editor_data, trace, editing)
        except Exception as error:
            if keep_key is not None:
                key = _authoring_key(scene_name)
                if self._scene_manager.is_registered(staged_scene):
                    if self._has_editor_attachment():
                        self._detach_editor_from_scene(save_state=False, clear_editor_scene_name=False)
                        self._detach_scene_from_render(scene_name, save_state=False)
                    self._scene_manager.close_scene(key)
                elif staged_scene.is_alive():
                    staged_scene.destroy()
                old_key = _authoring_key(old_scene_name)
                if not self._scene_manager.rekey_scene(keep_key, old_key):
                    raise RuntimeError(f"Cannot restore scene '{old_scene_name}'") from error
                self._editing = previous
                self._set_editor_scene_name(old_scene_name)
                if self._has_editor_attachment():
                    self._attach_editor_to_scene(old_key, restore_state=True)
                    self._attach_scene_to_render(old_scene_name)
                self._sync_scene_tree()
                self._observe_scene_events(self._get_scene())
                self._update_window_title()
            raise
        if keep_key is not None:
            self._scene_manager.close_scene(keep_key)

    def _publish_scene(self, scene_name, path, staged_scene, editor_data, trace, editing):
        with trace.stage("commit-register-scene"):
            scene_key = _authoring_key(scene_name)
            if not self._scene_manager.register_scene(
                scene_key,
                staged_scene.scene_handle(),
            ):
                if staged_scene.is_alive():
                    staged_scene.destroy()
                raise RuntimeError(f"Failed to register loaded scene '{scene_name}'")
            self._scene_manager.set_scene_path(scene_key, path)
            self._scene_manager.set_mode(scene_key, SceneMode.STOP)
            self._set_editor_scene_name(scene_name)
            self._editing = editing

        with trace.stage("commit-scene-tree"):
            self._sync_scene_tree()
        with trace.stage("commit-observe-scene"):
            self._observe_scene_events(self._get_scene())
        inspector = self._get_inspector_controller()
        if inspector is not None:
            with trace.stage("commit-inspector"):
                inspector.set_scene(self._get_scene())
                inspector.clear()

        if self._has_editor_attachment():
            with trace.stage("commit-attach-editor"):
                self._attach_editor_to_scene(
                    _authoring_key(scene_name),
                    restore_state=False,
                )
            with trace.stage("commit-attach-render"):
                self._attach_scene_to_render(scene_name)

        state_io = self._get_editor_state_io()
        if state_io is not None:
            with trace.stage("commit-apply-editor-state"):
                try:
                    state_io.apply(editor_data)
                except Exception as e:
                    log.error(f"Failed to apply editor state for '{path}': {e}")
        with trace.stage("commit-rendering-changed"):
            self._on_rendering_changed()
        with trace.stage("commit-viewport-update"):
            self._request_viewport_update()
        with trace.stage("commit-window-title"):
            self._update_window_title()
        from termin.project.settings import ProjectSettingsManager

        with trace.stage("commit-project-settings"):
            ProjectSettingsManager.instance().set_last_scene(path)
        log.info(f"Loaded: {path}")

    def _resolve_scene_location(self, path: str) -> tuple[Path, str] | None:
        project_path = self._get_project_path()
        try:
            if not project_path:
                raise ValueError("a project must be open before loading or saving a scene")
            root = Path(project_path).resolve()
            return root, project_scene_identity(root, path)
        except ValueError as e:
            self._report_invalid_scene_path(path, str(e))
            return None

    def _report_invalid_scene_path(self, path: str, reason: str) -> None:
        project_path = self._get_project_path()
        dialogs = self._get_dialog_service()
        if dialogs is not None:
            dialogs.show_error(
                "Invalid Scene Path",
                f"The scene file must be a .scene file inside the project directory.\n\n"
                f"Scene: {path}\n"
                f"Project: {project_path or '(no project)'}\n"
                f"Reason: {reason}",
            )
        log.error(
            f"Invalid scene path: scene={path} "
            f"project={project_path or '(no project)'} reason={reason}"
        )

    def load_last_scene(self) -> None:
        from termin.project.settings import ProjectSettingsManager

        psm = ProjectSettingsManager.instance()
        project_scene = psm.get_last_scene()
        if project_scene is not None and Path(project_scene).is_file():
            self.load_scene_from_file(project_scene)

    def _sync_scene_tree(self) -> None:
        scene_tree = self._get_scene_tree_controller()
        if scene_tree is None:
            return
        scene_tree.set_scene(self._get_scene())
        scene_tree.rebuild()

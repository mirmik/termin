"""
EditorSceneAttachment — manages editor connection to a scene.

Handles:
- Creating/destroying EditorEntities in the scene
- Creating/removing editor viewport
- Caching editor state while switching live scenes
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any, Callable

from termin.editor_core.debug_geometry import (
    legacy_debug_geometry,
    restore_debug_geometry,
    scene_debug_geometry_flags,
)

if TYPE_CHECKING:
    from termin.scene import TcScene as Scene
    from termin.render_components.camera import CameraComponent
    from termin.display import Display
    from termin.viewport import Viewport
    from termin.scene import Entity
    from termin.render_framework import RenderPipeline
    from termin.editor_core.editor_camera import EditorCameraManager
    RenderingController = Any



class EditorSceneAttachment:
    """
    Manages editor attachment to a scene.

    One attachment = one scene being edited in one display.

    Lifecycle:
    - attach(scene): Create EditorEntities, viewport
    - detach(): Cache state, remove EditorEntities, cleanup

    Properties:
    - scene: Currently attached scene (or None)
    - camera: Editor camera component (or None)
    - editor_entities: Root entity for editor objects (or None)
    - viewport: Editor viewport (or None)
    """

    def __init__(
        self,
        display: "Display",
        rendering_controller: "RenderingController",
        rendering_manager,
        make_editor_pipeline: Callable[[], "RenderPipeline"],
        camera_overlay_factory: Callable[["Entity", object], "Entity | None"] | None = None,
        request_render: Callable[[], None] | None = None,
    ):
        """
        Initialize EditorSceneAttachment.

        Args:
            display: Display to create viewport in.
            rendering_controller: Controller for viewport management.
            make_editor_pipeline: Factory for creating editor pipeline.
        """
        self._display = display
        self._rendering_controller = rendering_controller
        self._rendering_manager = rendering_manager
        self._make_editor_pipeline = make_editor_pipeline
        self._camera_overlay_factory = camera_overlay_factory
        self._request_render = request_render

        # State (set when attached)
        self._attached_scene: "Scene | None" = None
        self._camera_manager: "EditorCameraManager | None" = None
        self._viewport: "Viewport | None" = None
        self._pipeline: "RenderPipeline | None" = None
        self._render_target = None
        self._camera_state_by_scene: dict[tuple[int, int], dict] = {}

    # --- Properties ---

    @property
    def scene(self) -> "Scene | None":
        """Currently attached scene."""
        return self._attached_scene

    @property
    def camera(self) -> "CameraComponent | None":
        """Editor camera component."""
        if self._camera_manager is None:
            return None
        return self._camera_manager.camera

    @property
    def editor_entities(self) -> "Entity | None":
        """Root entity for editor objects."""
        if self._camera_manager is None:
            return None
        return self._camera_manager.editor_entities

    @property
    def viewport(self) -> "Viewport | None":
        """Editor viewport."""
        return self._viewport

    @property
    def is_attached(self) -> bool:
        """True if currently attached to a scene."""
        return self._attached_scene is not None

    @property
    def camera_manager(self) -> "EditorCameraManager | None":
        """EditorCameraManager instance."""
        return self._camera_manager

    # --- Attach/Detach ---

    def attach(
        self,
        scene: "Scene",
        restore_state: bool = True,
        transfer_camera_state: bool = False,
    ) -> None:
        """
        Attach editor to a scene.

        Creates EditorEntities in the scene and creates viewport.

        Args:
            scene: Scene to attach to.
            restore_state: If True, restore cached or legacy editor state.
            transfer_camera_state: If True, transfer camera state from previous scene
                                   (ignores restore_state).
        """
        # Preserve visibility when the editor view follows a runtime scene.
        old_camera_data = None
        old_debug_geometry = {}
        if transfer_camera_state and self._camera_manager is not None:
            old_camera_data = self._camera_manager.get_camera_data()
            if self._attached_scene is not None:
                old_debug_geometry = scene_debug_geometry_flags(self._attached_scene)

        if self._attached_scene is not None:
            self.detach(save_state=True)

        from termin.editor_core.editor_camera import EditorCameraManager

        # Create EditorEntities in scene
        self._camera_manager = EditorCameraManager(
            camera_overlay_factory=self._camera_overlay_factory,
            request_render=self._request_render,
        )
        self._camera_manager.attach_to_scene(scene)

        legacy_camera_data = self._take_legacy_camera_data(scene)

        # Restore state. Transferred state wins over a per-scene live-session
        # cache, which in turn wins over legacy serialized scene metadata.
        if transfer_camera_state and old_camera_data is not None:
            self._camera_manager.set_camera_data(old_camera_data)
            restore_debug_geometry(scene, old_debug_geometry)
        elif restore_state:
            cached_camera_data = self._camera_state_by_scene.get(
                self._scene_identity(scene)
            )
            if cached_camera_data is not None:
                self._camera_manager.set_camera_data(cached_camera_data)
            elif isinstance(legacy_camera_data, dict):
                self._camera_manager.set_camera_data(legacy_camera_data)
                restore_debug_geometry(scene, legacy_debug_geometry(legacy_camera_data))

        # Remove any existing viewports from this display
        self._remove_display_viewports()

        # The editor render target is stable for the lifetime of this
        # attachment. Scene switches only rebind scene/camera/pipeline.
        rt = self._ensure_render_target()
        rt.scene = scene
        cam = self._camera_manager.camera
        rt.camera = cam
        rt.pipeline = self._pipeline
        rt.locked = True

        # Create editor viewport and assign render target
        self._viewport = self._display.create_viewport(
            scene=scene,
            camera=self._camera_manager.camera,
            rect=(0.0, 0.0, 1.0, 1.0),
        )
        self._viewport.name = "(Editor)"
        self._viewport.render_target = rt
        self._viewport.internal_entities = self._camera_manager.editor_entities
        self._camera_manager.camera.add_viewport(self._viewport)
        if not self._rendering_manager.register_viewport_attachment(
            self._display,
            self._viewport,
            False,
        ):
            self._camera_manager.camera.remove_viewport(self._viewport)
            self._display.remove_viewport(self._viewport)
            self._viewport = None
            raise RuntimeError("Failed to register editor viewport attachment")

        # Start components in internal_entities hierarchy
        self._start_internal_entities()

        self._attached_scene = scene

        # Editor attachment is separate from scene render attachment: it only
        # creates the editor viewport/tools. Scene-owned viewports are mounted
        # by explicit render orchestration such as Attach UI or GameModeModel.
        # Scene lifecycle remains owned exclusively by SceneManager mode
        # transitions; presenting an already active scene must not emit a
        # second on_scene_active callback.
        if self._rendering_controller is not None:
            self._rendering_controller._viewport_list.refresh()
            self._rendering_controller._refresh_render_targets()

    def detach(self, save_state: bool = True) -> None:
        """
        Detach editor from current scene.

        Caches state in the attachment session, removes EditorEntities, and
        cleans up the viewport. Editor-only state is never written into scene
        metadata.

        Args:
            save_state: If True, retain state for a later live-scene reattach.
        """
        if self._attached_scene is None:
            return

        if save_state:
            self.save_state()

        # Remove viewport
        if self._viewport is not None:
            # Clear viewport references to scene entities BEFORE removing
            # (prevents crash when viewport_list.refresh() accesses stale pointers)
            self._viewport.internal_entities = None

            # Remove from camera
            if self._camera_manager is not None and self._camera_manager.camera is not None:
                self._camera_manager.camera.remove_viewport(self._viewport)

            if self._rendering_controller is not None:
                # Clear viewport state (output_fbo)
                state = self._rendering_controller.get_viewport_state(self._viewport)
                if state is not None:
                    state.clear_all()
                    self._rendering_controller._manager.remove_viewport_state(self._viewport)

            # Keep the editor render target/pipeline alive across scene
            # switches. Only remove the viewport binding.
            self._rendering_manager.unregister_viewport_attachment(self._viewport)
            self._display.remove_viewport(self._viewport)
            self._viewport = None

        if self._render_target is not None:
            self._render_target.scene = None
            self._render_target.camera = None

        # Remove EditorEntities from scene
        if self._camera_manager is not None:
            self._camera_manager.detach_from_scene()
            self._camera_manager = None

        self._attached_scene = None

        if self._rendering_controller is not None:
            self._rendering_controller._viewport_list.refresh()
            self._rendering_controller._refresh_render_targets()

    def close(self, save_state: bool = True) -> None:
        """Detach and release the attachment-owned target and pipeline."""
        self.detach(save_state=save_state)
        if self._render_target is not None:
            self._render_target.locked = False
            self._render_target.free()
            self._render_target = None
        if self._pipeline is not None:
            self._pipeline.destroy()
            self._pipeline = None

    # --- State management ---

    def save_state(self) -> None:
        """Cache current editor state without mutating serialized scene data."""
        if self._attached_scene is None or self._camera_manager is None:
            return
        camera_data = self._camera_manager.get_camera_data()
        if camera_data is not None:
            self._camera_state_by_scene[
                self._scene_identity(self._attached_scene)
            ] = camera_data

    def get_camera_data(self) -> dict | None:
        """Get current camera data for serialization."""
        if self._camera_manager is None:
            return None
        return self._camera_manager.get_camera_data()

    def set_camera_data(self, data: dict) -> None:
        """Apply camera data."""
        if self._camera_manager is None:
            return
        self._camera_manager.set_camera_data(data)

    @staticmethod
    def _scene_identity(scene: "Scene") -> tuple[int, int]:
        handle = scene.scene_handle()
        return int(handle.index), int(handle.generation)

    @staticmethod
    def _take_legacy_camera_data(scene: "Scene") -> dict | None:
        data = scene.get_metadata_value("termin.editor.entities_data")
        if data is None:
            return None
        # The canonical persisted location is top-level editor.camera. Remove
        # the old scene metadata as soon as the scene enters an editor session
        # so the next save emits only the canonical representation.
        scene.clear_metadata_value("termin.editor.entities_data")
        return data if isinstance(data, dict) else None

    # --- Internal helpers ---

    def _start_internal_entities(self) -> None:
        """Call start() on all components in internal_entities hierarchy."""
        if self._camera_manager is None:
            return
        root = self._camera_manager.editor_entities
        if root is not None:
            self._start_entity_hierarchy(root)

    def _start_entity_hierarchy(self, entity: "Entity") -> None:
        """Recursively call start() on all components in entity and children."""
        from termin.scene import PythonComponent

        for comp in entity.components:
            if isinstance(comp, PythonComponent):
                comp.start()

        for child_tf in entity.transform.children:
            if child_tf.entity is not None:
                self._start_entity_hierarchy(child_tf.entity)

    def _ensure_render_target(self):
        if self._pipeline is None:
            self._pipeline = self._make_editor_pipeline()
        if self._render_target is None:
            from termin.render_framework._render_framework_native import render_target_new
            self._render_target = render_target_new("(Editor)")
            self._render_target.dynamic_resolution = True
            self._render_target.locked = True
        return self._render_target

    def _remove_display_viewports(self) -> None:
        """Remove all viewports from this display."""
        if not self._display.viewports:
            return

        for vp in list(self._display.viewports):
            # Remove from camera
            if vp.render_target is not None and vp.render_target.camera is not None:
                vp.render_target.camera.remove_viewport(vp)
            # Destroy pipeline
            if vp.render_target is not None and vp.render_target.pipeline is not None:
                vp.render_target.pipeline.destroy()
            if self._rendering_controller is not None:
                state = self._rendering_controller.get_viewport_state(vp)
                if state is not None:
                    state.clear_all()
                    self._rendering_controller._manager.remove_viewport_state(vp)
            self._rendering_manager.unregister_viewport_attachment(vp)
            self._display.remove_viewport(vp)

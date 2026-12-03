"""Native viewport projection of editor-camera mode state and actions."""

from __future__ import annotations

from collections.abc import Callable
import logging

from termin.editor_core.debug_geometry import debug_geometry_settings
from termin.gui_native import Button, CommandData, CommandModel, IconButton, Point, UiScriptLoader
from termin.render import scene_render_mount
from termin.stdlib import stdlib_root


_logger = logging.getLogger(__name__)
_OVERLAY_NAME = "editor-camera"
_SCRIPT_PATH = stdlib_root() / "uiscript/editor_camera_ui.uiscript"


class NativeEditorCameraOverlayProjection:
    """Own the native widgets and bind them to a toolkit-neutral controller."""

    def __init__(self, viewport, loaded, controller) -> None:
        self._viewport = viewport
        self._loaded = loaded
        self._controller = controller
        self._buttons: dict[str, IconButton] = {}
        self._debug_button: Button | None = None
        self._debug_commands = CommandModel()
        self._debug_menu = viewport.document.create_menu(self._debug_commands)
        self._debug_geometry = None
        self._debug_items = None
        self._runtime_bound = False
        self._closed = False

    @classmethod
    def create(cls, viewport) -> "NativeEditorCameraOverlayProjection":
        camera = viewport.camera
        if camera is None or camera.entity is None:
            raise RuntimeError("native editor camera is unavailable for its overlay")

        from termin.editor_core.editor_camera_ui_controller import (
            EditorCameraUIController,
        )

        controller = camera.entity.get_component(EditorCameraUIController)
        if controller is None:
            raise RuntimeError("editor camera has no EditorCameraUIController")

        loaded = UiScriptLoader().load(_SCRIPT_PATH, document=viewport.document)
        projection = None
        try:
            viewport.install_overlay(_OVERLAY_NAME, loaded)
            projection = cls(viewport, loaded, controller)
            projection._bind_buttons()
            projection.rebind_camera()
            return projection
        except Exception:
            _logger.exception("Failed to create native editor-camera overlay")
            if projection is not None:
                projection.close()
            elif not viewport.remove_overlay(_OVERLAY_NAME):
                loaded.close()
            raise

    def _bind_buttons(self) -> None:
        actions = {
            "wireframe_btn": lambda: self._controller.toggle_wireframe(),
            "ortho_btn": lambda: self._controller.toggle_projection(),
            "view_3d_btn": lambda: self._controller.set_view_mode("3D"),
            "view_xz_btn": lambda: self._controller.set_view_mode("XZ"),
            "view_xy_btn": lambda: self._controller.set_view_mode("XY"),
            "gizmo_orientation_btn": lambda: (
                self._controller.toggle_gizmo_orientation()
            ),
        }
        for name, action in actions.items():
            button = self._loaded.named(name)
            if not isinstance(button, IconButton):
                raise TypeError(f"editor-camera widget {name!r} is not an IconButton")
            button.connect_clicked(lambda next_action=action: self._invoke(next_action))
            self._buttons[name] = button

        debug_button = self._loaded.named("debug_geometry_btn")
        if not isinstance(debug_button, Button):
            raise TypeError("editor-camera debug_geometry_btn is not a Button")
        self._debug_button = debug_button
        debug_button.connect_clicked(self._show_debug_geometry_menu)
        self._debug_menu.connect_activated(self._set_debug_geometry)

    def _show_debug_geometry_menu(self) -> None:
        if self._debug_geometry is None or self._debug_button is None:
            return
        if self._debug_menu.open:
            self._debug_menu.dismiss()
        else:
            self._sync_debug_commands()
            button = self._debug_button.widget.bounds_in_document
            viewport = self._viewport.root.bounds_in_document
            menu_top = button.y + button.height
            self._debug_menu.max_visible_height = max(1.0, viewport.y + viewport.height - menu_top - 4.0)
            if not self._debug_menu.show(Point(button.x, menu_top), viewport):
                _logger.error("Failed to show debug geometry menu")
        self._viewport._request_render()

    def _sync_debug_commands(self) -> bool:
        items = debug_geometry_settings(self._debug_geometry)
        if items == self._debug_items:
            return False
        self._debug_items = items
        commands = [
            CommandData(item.stable_id, item.label, checkable=True, checked=item.enabled)
            for item in items
        ]
        self._debug_commands.set_commands(commands or [
            CommandData("empty", "No debug geometry types", enabled=False)
        ])
        return True

    def refresh_debug_geometry_menu(self) -> None:
        if self._debug_menu.open and self._sync_debug_commands():
            self._viewport._request_render()

    def _set_debug_geometry(self, _index: int, _command_id: int, command: CommandData) -> None:
        mount = self._debug_geometry
        if mount is None:
            return
        # A registered type may have disappeared while its menu was open.
        if any(entry.stable_id == command.stable_id for entry in debug_geometry_settings(mount)):
            mount.set_debug_geometry_enabled(command.stable_id, command.checked)
        self._debug_items = None
        self._viewport._request_render()

    def _invoke(self, action: Callable[[], None]) -> None:
        action()
        self.sync_buttons()

    def rebind_camera(self) -> None:
        """Rebind capabilities after the editor attachment changes scenes."""

        camera = self._viewport.camera
        if camera is None:
            raise RuntimeError("editor scene switch left the native viewport without a camera")
        self.unbind_camera()

        next_controller = camera.entity.get_component(type(self._controller))
        if next_controller is None:
            raise RuntimeError("new editor camera has no camera-mode controller")
        scene = self._viewport.attachment.scene
        if scene is None:
            raise RuntimeError("editor scene switch left the native viewport without a scene")
        self._controller = next_controller
        # Editor cameras live outside the scene. The attached scene owns visibility.
        self._debug_geometry = scene_render_mount(scene)
        self._controller.bind_runtime(
            camera=camera,
            gizmo=self._viewport.interaction.transform_gizmo,
            request_render=self._viewport._request_render,
            set_editor_work_plane=self._viewport.apply_work_plane,
        )
        self._runtime_bound = True
        self.sync_buttons()

    def unbind_camera(self) -> None:
        """Drop runtime capabilities before the attached scene is destroyed."""

        if self._debug_menu.open:
            self._debug_menu.dismiss()
        self._debug_geometry = None
        self._debug_items = None
        if not self._runtime_bound:
            return
        self._controller.unbind_runtime()
        self._runtime_bound = False

    def sync_buttons(self) -> None:
        state = self._controller
        view_mode = state.view_mode
        values = {
            "wireframe_btn": state.wireframe_enabled,
            "ortho_btn": state.ortho_enabled or view_mode != "3D",
            "view_3d_btn": view_mode == "3D",
            "view_xz_btn": view_mode == "XZ",
            "view_xy_btn": view_mode == "XY",
            "gizmo_orientation_btn": state.gizmo_world_orientation_enabled,
        }
        for name, active in values.items():
            self._buttons[name].active = active
        self._buttons["ortho_btn"].widget.enabled = view_mode == "3D"
        self._buttons["gizmo_orientation_btn"].widget.enabled = view_mode == "3D"

        gizmo = self._buttons["gizmo_orientation_btn"]
        gizmo.set_icon("G" if state.gizmo_world_orientation_enabled else "L")
        gizmo.tooltip = (
            "Transform Gizmo: Global"
            if state.gizmo_world_orientation_enabled
            else "Transform Gizmo: Local"
        )

    def close(self) -> None:
        if self._closed:
            return
        self._closed = True
        self.unbind_camera()
        self._buttons.clear()
        self._debug_button = None
        if not self._viewport.document.destroy_widget_recursive(self._debug_menu.handle):
            _logger.error("Failed to destroy debug geometry menu")
        if not self._viewport.remove_overlay(_OVERLAY_NAME):
            _logger.error("Native editor-camera overlay was already detached")


__all__ = ["NativeEditorCameraOverlayProjection"]

from __future__ import annotations
from types import SimpleNamespace

from termin.editor_native.camera_overlay import NativeEditorCameraOverlayProjection
from termin.gui_native import (
    EventResult, KeyCode, KeyEvent, KeyEventType, PointerEvent, PointerEventType,
    Rect, TcDocument, tc_ui_document_create, tc_ui_document_destroy,
)
from termin.render import DebugGeometryTypeRegistration


class _Controller:
    def __init__(self) -> None:
        self.wireframe_enabled = False
        self.ortho_enabled = False
        self.gizmo_world_orientation_enabled = False
        self.view_mode = "3D"
        self.bindings = []
        self.unbind_count = 0

    def bind_runtime(self, **capabilities) -> None:
        self.bindings.append(capabilities)

    def unbind_runtime(self) -> None:
        self.unbind_count += 1

    def toggle_wireframe(self) -> None:
        self.wireframe_enabled = not self.wireframe_enabled

    def toggle_projection(self) -> None:
        self.ortho_enabled = not self.ortho_enabled

    def toggle_gizmo_orientation(self) -> None:
        self.gizmo_world_orientation_enabled = not self.gizmo_world_orientation_enabled

    def set_view_mode(self, mode: str) -> None:
        self.view_mode = mode


class _Entity:
    def __init__(self, controller) -> None:
        self.controller = controller
        self.scene = object()

    def get_component(self, _component_type):
        return self.controller


class _Viewport:
    def __init__(self, document: TcDocument, controller) -> None:
        self.document = document
        self.root = SimpleNamespace(bounds_in_document=Rect(0, 0, 500, 300))
        self.camera = SimpleNamespace(entity=_Entity(controller))
        self.attachment = SimpleNamespace(scene=object())
        self.interaction = SimpleNamespace(transform_gizmo=object())
        self._request_render = lambda: None
        self.loaded = None

    def apply_work_plane(self, _plane) -> None:
        pass

    def install_overlay(self, name: str, loaded) -> None:
        assert name == "editor-camera"
        self.loaded = loaded

    def remove_overlay(self, name: str) -> bool:
        assert name == "editor-camera"
        if self.loaded is None:
            return False
        self.loaded.close()
        self.loaded = None
        return True


class _Mount:
    def __init__(self) -> None:
        self.flags = {}

    def debug_geometry_enabled(self, stable_id: str) -> bool:
        return self.flags.get(stable_id, False)

    def set_debug_geometry_enabled(self, stable_id: str, enabled: bool) -> None:
        self.flags[stable_id] = enabled


def _click_debug_button(viewport: _Viewport) -> None:
    debug_button = viewport.loaded.named("debug_geometry_btn")
    debug_button.widget.bounds = Rect(10, 10, 116, 28)
    pointer = PointerEvent()
    pointer.x = 15
    pointer.y = 15
    pointer.type = PointerEventType.Down
    assert debug_button.widget.dispatch_pointer_event(pointer) == EventResult.Handled
    pointer.type = PointerEventType.Up
    assert debug_button.widget.dispatch_pointer_event(pointer) == EventResult.Handled


def _activate_debug_command(projection, document, stable_id) -> None:
    index = next(
        index for index, command in enumerate(projection._debug_commands.commands)
        if command.data.stable_id == stable_id
    )
    key = KeyEvent()
    key.type = KeyEventType.Down
    key.key = KeyCode.Down
    for _ in range(projection._debug_commands.command_count):
        if projection._debug_menu.current_index == index:
            break
        assert document.dispatch_key_event(key) == EventResult.Handled
    assert projection._debug_menu.current_index == index
    key.key = KeyCode.Enter
    assert document.dispatch_key_event(key) == EventResult.Handled


def test_native_camera_overlay_loads_shared_script_binds_actions_and_closes(
    monkeypatch,
) -> None:
    document = tc_ui_document_create()
    controller = _Controller()
    viewport = _Viewport(document, controller)
    debug_geometry = _Mount()
    monkeypatch.setattr(
        "termin.editor_native.camera_overlay.scene_render_mount",
        lambda scene: debug_geometry if scene is viewport.attachment.scene else None,
    )

    projection = NativeEditorCameraOverlayProjection.create(viewport)
    assert viewport.loaded is not None
    assert controller.bindings[-1]["camera"] is viewport.camera
    assert projection._debug_geometry is debug_geometry
    pointer = PointerEvent()
    pointer.x = 4.0
    pointer.y = 4.0

    for mode in ("xz", "xy", "3d"):
        button = viewport.loaded.named(f"view_{mode}_btn")
        button.widget.bounds = Rect(0.0, 0.0, 30.0, 30.0)
        pointer.type = PointerEventType.Down
        assert button.widget.dispatch_pointer_event(pointer) == EventResult.Handled
        pointer.type = PointerEventType.Up
        assert button.widget.dispatch_pointer_event(pointer) == EventResult.Handled
        assert controller.view_mode == mode.upper()
        assert button.active
        assert viewport.loaded.named("ortho_btn").widget.enabled == (mode == "3d")

    projection.unbind_camera()
    assert controller.unbind_count == 1
    projection.close()
    assert controller.unbind_count == 1
    assert viewport.loaded is None
    assert document.live_widget_count == 0
    tc_ui_document_destroy(document)


def test_native_camera_overlay_rebinds_actions_to_new_scene_controller(monkeypatch) -> None:
    document = tc_ui_document_create()
    first = _Controller()
    viewport = _Viewport(document, first)
    first_mount, second_mount = _Mount(), _Mount()
    first_scene, second_scene = viewport.attachment.scene, object()
    mounts = {first_scene: first_mount, second_scene: second_mount}
    monkeypatch.setattr("termin.editor_native.camera_overlay.scene_render_mount", mounts.__getitem__)
    kind = DebugGeometryTypeRegistration("test.overlay.rebind", "Probe", "Tests", False)
    assert kind
    projection = NativeEditorCameraOverlayProjection.create(viewport)
    _click_debug_button(viewport)
    assert projection._debug_menu.open

    second = _Controller()
    viewport.camera = SimpleNamespace(entity=_Entity(second))
    viewport.attachment.scene = second_scene
    projection.rebind_camera()
    assert not projection._debug_menu.open
    _click_debug_button(viewport)
    _activate_debug_command(projection, document, "test.overlay.rebind")
    assert not first_mount.flags
    assert second_mount.flags == {"test.overlay.rebind": True}
    assert first.unbind_count == 1
    projection.close()

    recreated = NativeEditorCameraOverlayProjection.create(viewport)
    assert second.bindings
    recreated.close()
    assert document.live_widget_count == 0
    tc_ui_document_destroy(document)


def test_native_debug_menu_updates_registration_and_shared_scene_flags(monkeypatch) -> None:
    document = tc_ui_document_create()
    viewport = _Viewport(document, _Controller())
    mount = _Mount()
    monkeypatch.setattr("termin.editor_native.camera_overlay.scene_render_mount", lambda _scene: mount)
    projection = NativeEditorCameraOverlayProjection.create(viewport)
    _click_debug_button(viewport)

    stable_id = "test.overlay.live-type"

    def commands():
        return {entry.data.stable_id: entry.data for entry in projection._debug_commands.commands}

    assert stable_id not in commands()
    kind = DebugGeometryTypeRegistration(stable_id, "Live Probe", "Tests", False)
    assert kind
    projection.refresh_debug_geometry_menu()
    assert commands()[stable_id].checkable
    assert not commands()[stable_id].checked

    mount.set_debug_geometry_enabled(stable_id, True)
    projection.refresh_debug_geometry_menu()
    assert commands()[stable_id].checked
    _activate_debug_command(projection, document, stable_id)
    assert not mount.debug_geometry_enabled(stable_id)

    _click_debug_button(viewport)
    assert stable_id in commands()
    del kind
    projection.refresh_debug_geometry_menu()
    assert stable_id not in commands()
    projection.close()
    assert document.live_widget_count == 0
    tc_ui_document_destroy(document)

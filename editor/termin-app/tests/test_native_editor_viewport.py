from __future__ import annotations
from termin.gui_native import tc_ui_document_create, tc_ui_document_destroy

from types import SimpleNamespace
from unittest.mock import Mock

import pytest

from termin.editor_native.editor_viewport import NativeEditorViewport
from termin.gui_native import UiScriptLoader


class _Surface:
    def __init__(self, device, width: int, height: int) -> None:
        self.device = device
        self.size = (width, height)
        self.closed = False

    def is_valid(self) -> bool:
        return not self.closed

    def get_tgfx_color_tex_id(self) -> int:
        return 17

    def framebuffer_size(self) -> tuple[int, int]:
        return self.size

    def resize(self, width: int, height: int) -> bool:
        self.size = (width, height)
        return True

    def dispatch_pointer_move(self, _x: float, _y: float) -> bool:
        return True

    def dispatch_pointer_button(
        self,
        _button: int,
        _action: int,
        _modifiers: int,
        _click_count: int,
    ) -> bool:
        return True

    def dispatch_scroll(self, _x: float, _y: float, _modifiers: int) -> bool:
        return True

    def dispatch_key(
        self,
        _key: int,
        _scancode: int,
        _action: int,
        _modifiers: int,
    ) -> bool:
        return True

    def dispatch_text(self, _codepoint: int) -> bool:
        return True

    def close(self) -> None:
        self.closed = True


class _Display:
    def __init__(self, device, width: int, height: int, *, name: str, editor_only: bool) -> None:
        self.device = device
        self.size = (width, height)
        self.name = name
        self.editor_only = editor_only
        self.index = 41
        self.generation = 1
        self.handle = (self.index, self.generation)
        self.destroyed = False

    @classmethod
    def offscreen(
        cls, device, width: int, height: int, *, name: str, editor_only: bool
    ):
        return cls(device, width, height, name=name, editor_only=editor_only)

    def is_valid(self) -> bool:
        return not self.destroyed

    def get_tgfx_color_tex_id(self) -> int:
        return 17

    def framebuffer_size(self) -> tuple[int, int]:
        return self.size

    def resize(self, width: int, height: int) -> bool:
        self.size = (width, height)
        return True

    def dispatch_pointer_move(self, _x, _y) -> bool:
        return True

    def dispatch_pointer_button(self, *_args) -> bool:
        return True

    def dispatch_wheel(self, *_args) -> bool:
        return True

    def dispatch_key(self, *_args) -> bool:
        return True

    def dispatch_text(self, _codepoint) -> bool:
        return True

    def destroy(self) -> None:
        self.destroyed = True


class _Selection:
    def __init__(self) -> None:
        self.selected = None
        self.on_selection_changed = None
        self.on_hover_changed = None

    def clear(self) -> None:
        self.selected = None

    def select(self, value) -> None:
        self.selected = value


class _Interaction:
    _instance = None

    def __init__(self) -> None:
        self.selection = _Selection()
        self.on_request_update = None
        self.on_entity_click = None
        self.on_viewport_pointer_event = None
        self.on_key = None
        self.on_transform_end = None
        self.after_render_count = 0
        self.gizmo_target = None
        self.transform_gizmo = _TransformGizmo()

    @classmethod
    def instance(cls):
        return cls._instance

    @classmethod
    def set_instance(cls, value) -> None:
        cls._instance = value

    def after_render(self) -> None:
        self.after_render_count += 1

    def set_gizmo_target(self, value) -> None:
        self.gizmo_target = value
        self.transform_gizmo.target = value

    def clear_callbacks(self) -> None:
        self.on_request_update = None
        self.on_transform_end = None
        self.on_key = None
        self.on_entity_click = None
        self.on_viewport_pointer_event = None
        self.selection.on_selection_changed = None
        self.selection.on_hover_changed = None


class _TransformGizmo:
    def __init__(self) -> None:
        self.target = None
        self.screen_scales = []

    def set_screen_scale(self, scale: float) -> None:
        self.screen_scales.append(scale)


class _Point:
    def __init__(self, value: float) -> None:
        self.value = value

    def __sub__(self, other: "_Point") -> "_Point":
        return _Point(self.value - other.value)

    def norm(self) -> float:
        return abs(self.value)


class _Entity:
    def __init__(self, position: float) -> None:
        self.transform = SimpleNamespace(
            global_position=_Point(position)
        )

    def valid(self) -> bool:
        return True


class _Attachment:
    instances = []

    def __init__(
        self,
        *,
        display,
        rendering_controller,
        rendering_manager,
        make_editor_pipeline,
        request_render,
    ) -> None:
        self.display = display
        self.rendering_controller = rendering_controller
        self.rendering_manager = rendering_manager
        self.make_editor_pipeline = make_editor_pipeline
        self.viewport = None
        self.camera = object()
        self.closed = False
        self.__class__.instances.append(self)

    def attach(self, scene, restore_state: bool) -> None:
        self.scene = scene
        self.restore_state = restore_state
        self.viewport = SimpleNamespace(_viewport_handle=lambda: (3, 9), render_target=None)

    def close(self, save_state: bool = True) -> None:
        self.save_state = save_state
        self.closed = True


class _RenderingManager:
    def __init__(self) -> None:
        self.added = []
        self.removed = []

    def add_editor_display(self, display) -> None:
        self.added.append(display)

    def remove_editor_display(self, display) -> None:
        self.removed.append(display)


def test_document_selection_can_clear_viewport_without_echoing_a_deselection():
    runtime = object.__new__(NativeEditorViewport)
    runtime.interaction = _Interaction()
    runtime._request_render = Mock()
    selected = []
    runtime.configure_interaction(
        on_selection_changed=selected.append, on_hover_changed=Mock(), on_entity_click=Mock(),
        on_pointer=Mock(), on_key=Mock(),
    )
    selection = runtime.interaction.selection
    selection.clear = lambda: selection.on_selection_changed(None)
    runtime.select_scene_object(None)
    assert not selected and runtime.interaction.gizmo_target is None
    selection.on_selection_changed("picked")
    assert selected == ["picked"]


def test_native_editor_viewport_uses_legacy_camera_relative_gizmo_scale():
    runtime = object.__new__(NativeEditorViewport)
    target = _Entity(3.0)
    interaction = _Interaction()
    interaction.selection.selected = target
    runtime.interaction = interaction
    runtime.attachment = SimpleNamespace(
        camera=SimpleNamespace(entity=_Entity(8.0))
    )
    renders = []
    runtime._request_render = lambda: renders.append(True)

    runtime.sync_gizmo_target(active_tools=0)

    assert interaction.gizmo_target is target
    assert interaction.transform_gizmo.screen_scales == [0.5]
    assert renders == [True]


def test_native_editor_viewport_owns_render_input_and_shutdown_chain(monkeypatch):
    import termin.display
    import termin.editor._editor_native as editor_native
    import termin.editor_core.editor_scene_attachment as attachment_module
    import termin.editor_native.camera_overlay as camera_overlay_module
    import termin.editor_native.orientation_cube as orientation_cube_module

    class CameraOverlay:
        instances = []

        def __init__(self, viewport) -> None:
            self.viewport = viewport
            self.rebind_count = 0
            self.unbind_count = 0
            self.closed = False
            self.__class__.instances.append(self)

        @classmethod
        def create(cls, viewport):
            return cls(viewport)

        def rebind_camera(self) -> None:
            self.rebind_count += 1

        def unbind_camera(self) -> None:
            self.unbind_count += 1

        def refresh_debug_geometry_menu(self) -> None:
            pass

        def close(self) -> None:
            self.closed = True

    class InputManager:
        def __init__(self, index: int, generation: int,
                     display_index: int, display_generation: int) -> None:
            self.args = (index, generation, display_index, display_generation)
            self.rebinds = []
            self.detached = False

        def rebind(self, index: int, generation: int,
                   display_index: int, display_generation: int) -> bool:
            self.rebinds.append((index, generation, display_index, display_generation))
            self.args = (index, generation, display_index, display_generation)
            self.detached = False
            return True

        def detach(self) -> None:
            self.detached = True

    monkeypatch.setattr(termin.display, "Display", _Display)
    monkeypatch.setattr(editor_native, "EditorInteractionSystem", _Interaction)
    monkeypatch.setattr(editor_native, "EditorViewportInputManager", InputManager)
    monkeypatch.setattr(attachment_module, "EditorSceneAttachment", _Attachment)
    monkeypatch.setattr(
        camera_overlay_module,
        "NativeEditorCameraOverlayProjection",
        CameraOverlay,
    )
    monkeypatch.setattr(orientation_cube_module, "NativeOrientationCube", CameraOverlay)
    _Attachment.instances.clear()
    _Interaction._instance = None

    document = tc_ui_document_create()
    parent = document.create_vstack("viewport-parent")
    manager = _RenderingManager()
    renders = []
    runtime = NativeEditorViewport.create(
        document,
        parent,
        device="device",
        rendering_manager=manager,
        scene="scene",
        request_ui_render=lambda: renders.append(True),
    )

    assert runtime.root.stable_id == "editor.viewport"
    assert manager.added == [runtime.display]
    assert runtime.attachment.scene == "scene"
    assert runtime.attachment.restore_state is False
    assert runtime.input_manager.args == (3, 9, 41, 1)
    assert runtime.widget.has_surface
    assert _Interaction.instance() is runtime.interaction

    loaded_overlay = UiScriptLoader().load_string(
        """
uiscript: 2
root:
  type: termin.gui.OverlayLayout
  name: test_overlay
  children:
    - type: termin.gui.IconButton
      name: test_button
      icon: T
      size: 26
""",
        document=document,
    )
    overlay_root = loaded_overlay.root.widget
    runtime.install_overlay("test", loaded_overlay)
    assert runtime.overlay_names == ("test",)
    assert document.root_count == 0
    with pytest.raises(ValueError, match="already installed"):
        runtime.install_overlay("test", loaded_overlay)
    assert renders == [True]
    renders.clear()

    target = Mock()
    runtime.attachment.viewport = SimpleNamespace(
        _viewport_handle=lambda: (7, 11), render_target=target
    )
    runtime.rebind_input_manager()
    assert runtime.input_manager.rebinds == [(7, 11, 41, 1)]
    assert runtime._camera_overlay.rebind_count == 1
    runtime.unbind_camera_overlay()
    assert runtime._camera_overlay.unbind_count == 1

    overlay_enabled = False

    def draw_overlays() -> bool:
        return overlay_enabled

    runtime.configure_interaction(
        on_selection_changed=lambda _entity: None,
        on_hover_changed=lambda _entity: None,
        on_entity_click=lambda _event: False,
        on_pointer=lambda _event: False,
        on_key=lambda _event: False,
        draw_overlays=draw_overlays,
    )
    runtime.after_render()
    assert runtime.interaction.after_render_count == 1
    assert not renders
    target.request_render.assert_not_called()
    overlay_enabled = True
    runtime.after_render()
    assert renders == [True]
    target.request_render.assert_called_once_with()

    runtime.close()
    assert CameraOverlay.instances[0].closed
    runtime.close()
    assert runtime.input_manager.detached
    assert runtime.attachment.closed
    assert manager.removed == [runtime.display]
    assert runtime.display.destroyed
    assert _Interaction.instance() is None
    assert not overlay_root.alive
    assert not runtime.root.alive
    assert document.live_widget_count == 1
    tc_ui_document_destroy(document)


def test_editor_interaction_callbacks_can_be_cleared_for_owner_shutdown():
    from termin.bootstrap import bootstrap_editor
    from termin.editor._editor_native import EditorInteractionSystem

    bootstrap_editor()
    interaction = EditorInteractionSystem()
    interaction.on_request_update = lambda: None
    interaction.on_transform_end = lambda _old, _new: None
    interaction.on_key = lambda _event: None
    interaction.on_entity_click = lambda _event: False
    interaction.on_viewport_pointer_event = lambda _event: False
    interaction.selection.on_selection_changed = lambda _entity: None
    interaction.selection.on_hover_changed = lambda _entity: None

    interaction.clear_callbacks()
    assert interaction.on_request_update is None
    assert interaction.on_transform_end is None
    assert interaction.on_key is None


def test_camera_update_respects_editor_lifecycle_flags():
    runtime = object.__new__(NativeEditorViewport)
    camera = SimpleNamespace(enabled=True, active_in_editor=True,
                             entity=SimpleNamespace(enabled=True), update=Mock())
    runtime.attachment = SimpleNamespace(camera=camera)
    runtime._closed = False
    runtime.update(.1)
    camera.update.assert_called_once_with(.1)
    camera.update.reset_mock()
    camera.active_in_editor = False
    runtime.update(.1)
    camera.active_in_editor = True
    camera.enabled = False
    runtime.update(.1)
    camera.enabled = True
    camera.entity.enabled = False
    runtime.update(.1)
    camera.entity.enabled = True
    runtime._closed = True
    runtime.update(.1)
    camera.update.assert_not_called()


def test_camera_continuous_demand_exists_only_during_enabled_transition():
    runtime = object.__new__(NativeEditorViewport)
    camera = SimpleNamespace(enabled=True, active_in_editor=True,
                             entity=SimpleNamespace(enabled=True), transitioning=False)
    runtime.attachment = SimpleNamespace(camera=camera)
    runtime._closed = False
    assert not runtime.needs_update
    camera.transitioning = True
    assert runtime.needs_update
    camera.active_in_editor = False
    assert not runtime.needs_update
    camera.active_in_editor = True
    camera.enabled = False
    assert not runtime.needs_update
    camera.enabled = True
    camera.entity.enabled = False
    assert not runtime.needs_update
    camera.entity.enabled = True
    camera.transitioning = False
    assert not runtime.needs_update
    camera.transitioning = True
    runtime._closed = True
    assert not runtime.needs_update

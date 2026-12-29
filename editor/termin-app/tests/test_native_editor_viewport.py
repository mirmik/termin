from unittest.mock import Mock, call

import pytest

from termin.base import Key
from termin.geombase import Vec3
from termin.gui_native import UiScriptLoader


@pytest.fixture
def events(editor_viewport):
    events = Mock()
    events.pointer.return_value = True
    events.draw.return_value = False
    editor_viewport.configure_interaction(
        on_selection_changed=events.selected, on_hover_changed=events.hover,
        on_entity_click=events.clicked, on_pointer=events.pointer,
        on_key=lambda event: events.key(event.key, event.viewport._viewport_handle()),
        on_transform_end=events.transform, draw_overlays=events.draw,
    )
    return events


def test_viewport_owns_display_input_and_overlays(editor_viewport, editor_scene, request_ui_render, events):
    from termin.editor._editor_native import EditorInteractionSystem

    runtime = editor_viewport
    document, display = runtime.document, runtime.display
    manager = runtime.rendering_manager
    assert runtime.root.stable_id == "editor.viewport"
    assert runtime.widget.has_surface and display.editor_only
    assert runtime.attachment.scene is editor_scene
    assert EditorInteractionSystem.instance() is runtime.interaction
    manager.add_editor_display.assert_called_once_with(display)

    overlay = UiScriptLoader().load_string("""
uiscript: 2
root:
  type: termin.gui.OverlayLayout
  name: test_overlay
""", document=document)
    root = overlay.root.widget
    request_ui_render.reset_mock()
    runtime.install_overlay("test", overlay)
    assert runtime.overlay_names == ("editor-camera", "test")
    assert document.root_count == 0
    with pytest.raises(ValueError, match="already installed"):
        runtime.install_overlay("test", overlay)
    request_ui_render.assert_called_once_with()

    def check_input():
        events.key.reset_mock()
        assert display.dispatch_pointer_button(120, 80, 0, 1, 0)
        assert display.dispatch_pointer_button(120, 80, 0, 0, 0)
        assert display.dispatch_key(Key.S.value, 0, 1, 0)
        events.key.assert_called_once_with(Key.S.value, runtime.attachment.viewport._viewport_handle())

    check_input()
    previous, = display.viewports
    runtime.unbind_camera_overlay()
    runtime.attachment.attach(editor_scene)
    runtime.rebind_input_manager()
    assert not previous.is_valid()
    check_input()

    current, = display.viewports
    runtime.close()
    runtime.close()
    manager.remove_editor_display.assert_called_once_with(display)
    assert not current.is_valid() and not display.is_valid()
    assert not runtime.attachment.is_attached
    assert EditorInteractionSystem.instance() is None
    interaction = runtime.interaction
    assert interaction.on_request_update is None
    assert interaction.on_transform_end is None and interaction.on_key is None
    assert interaction.selection.on_selection_changed is None
    assert interaction.selection.on_hover_changed is None
    assert not root.alive and not runtime.root.alive
    assert document.live_widget_count == 1


def test_document_selection_syncs_gizmo_without_echoing_selection(editor_viewport, events, request_ui_render, monkeypatch):
    runtime = editor_viewport
    target = runtime.attachment.scene.create_entity("Selected")
    gizmo = runtime.interaction.transform_gizmo
    scales = []
    monkeypatch.setattr(type(gizmo), "set_screen_scale", lambda self, scale: scales.append(scale))
    target.transform.set_global_position(runtime.camera.entity.transform.global_position + Vec3(3, 0, 4))
    request_ui_render.reset_mock()
    runtime.select_scene_object(target)
    assert gizmo.target == target
    assert scales == pytest.approx([0.5])
    request_ui_render.assert_called_once_with()

    runtime.select_scene_object(None)
    assert not gizmo.target.valid()
    events.selected.assert_not_called()
    runtime.interaction.selection.select(target)
    events.selected.assert_called_once_with(target)


def test_overlay_requests_another_frame_only_when_drawn(editor_viewport, events, request_ui_render, monkeypatch):
    target = editor_viewport.attachment.viewport.render_target
    requests = []
    monkeypatch.setattr(type(target), "request_render", lambda rt: requests.append((rt.index, rt.generation)))
    request_ui_render.reset_mock()
    editor_viewport.after_render()
    request_ui_render.assert_not_called()
    assert not requests

    events.draw.return_value = True
    editor_viewport.after_render()
    assert events.draw.call_args_list == [call(), call()]
    assert requests == [(target.index, target.generation)]
    request_ui_render.assert_called_once_with()


def test_only_an_enabled_camera_advances_and_requests_frames_during_transition(editor_viewport):
    runtime = editor_viewport
    camera = runtime.camera
    assert not runtime.needs_update
    camera.enter_axis_view(5.0)
    assert runtime.needs_update

    def check_paused():
        assert not runtime.needs_update
        runtime.update(1.0)
        assert camera.transitioning

    camera.active_in_editor = False
    check_paused()
    camera.active_in_editor = True
    camera.enabled = False
    check_paused()
    camera.enabled = True
    camera.entity.enabled = False
    check_paused()
    camera.entity.enabled = True
    assert runtime.needs_update
    runtime.update(1.0)
    assert not camera.transitioning and not runtime.needs_update

    camera.leave_axis_view()
    assert runtime.needs_update
    runtime.close()
    runtime.update(1.0)
    assert not runtime.needs_update

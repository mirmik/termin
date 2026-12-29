from __future__ import annotations

import gc
import weakref
from types import SimpleNamespace
from unittest.mock import Mock, call

import pytest

from termin.editor_native.display_workspace import NativeDisplayWorkspace
from termin.editor_native.runtime_automation import EditorRuntimeAutomation
from termin.gui_native import PresentationMetrics, Rect, Size


class _Display:
    next_index = 10

    def __init__(self, device, width: int, height: int, *, name: str) -> None:
        self.device = device
        self.size = (width, height)
        self.name = name
        self.index = self.__class__.next_index
        self.generation = 1
        self.handle = (self.index, self.generation)
        self.__class__.next_index += 1
        self.destroyed = False
        self.enabled = True
        self.viewports = []

    @classmethod
    def offscreen(cls, device, width: int, height: int, *, name: str, **_kwargs):
        return cls(device, width, height, name=name)

    def is_valid(self) -> bool:
        return not self.destroyed

    def get_tgfx_color_tex_id(self) -> int:
        return 17

    def framebuffer_size(self) -> tuple[int, int]:
        return self.size

    def resize(self, width: int, height: int) -> bool:
        self.size = (width, height)
        return True

    def add_viewport(self, viewport) -> None:
        self.viewports.append(viewport)

    def remove_viewport(self, viewport) -> None:
        self.viewports.remove(viewport)

    def destroy(self) -> None:
        self.destroyed = True


@pytest.mark.parametrize("offscreen", [True, False])
def test_capture_resolves_display_resized_during_tab_layout(monkeypatch, offscreen, make_ui_host, tmp_path):
    host = make_ui_host(offscreen=offscreen)
    document = host.document
    calls = []
    document.presentation_metrics = PresentationMetrics(1.0, 1.0, Size(480, 300))
    widget = document.create_viewport3d()
    display = _Display("device", 800, 600, name="Game")
    widget.set_surface_host(display)
    page = SimpleNamespace(bounds_in_document=Rect(0, 0, 480, 300))
    published = [display.size]
    manager = SimpleNamespace()

    def render_pending():
        calls.append(("publish", display.size))
        published[0] = display.size

    manager.render_pending = render_pending
    manager.has_cached_presentation = lambda current: published[0] == current.size
    workspace = SimpleNamespace(
        rendering_manager=manager,
        selected_display_presentation=lambda: (display, widget, page),
    )
    target = host.composition if offscreen else host.adapter
    target.wait_idle.side_effect = lambda: calls.append("wait")
    if offscreen:
        target.latest_frame_texture, target.latest_frame_size = "ui", (480, 300)
    else:
        target.color_target, target.framebuffer_size = "ui", (480, 300)

    def render():
        widget.widget.layout(Rect(40, 20, 400, 260))
        calls.append(("compose", display.size, published[0]))
        return True

    def read(source, device, **options):
        assert source == "ui" and device is host.device
        assert options["source_is_linear"]
        assert (options["width"], options["height"]) == (480, 300)
        calls.append("read")
        return {"width": 480, "height": 300, "path": options["output_path"]}

    target.render_frame.side_effect = render
    monkeypatch.setattr("termin.graphics.mcp.capture_texture_screenshot", read)
    runtime = EditorRuntimeAutomation(
        None, lambda: None, None, workspace, host, "offscreen" if offscreen else "windowed",
    )
    output = str(tmp_path / "native.png")
    capture = runtime.capture_screenshot(output_path=output, include_image=False)
    assert capture["path"] == output
    assert capture["display"]["screenshot_rect"] == [40, 20, 400, 260]
    assert calls == [
        ("compose", (400, 260), (800, 600)),
        ("publish", (400, 260)),
        ("compose", (400, 260), (400, 260)),
        "wait", "read",
    ]
    calls.clear()
    runtime.capture_screenshot(output_path=None, include_image=False)
    assert calls == [("compose", (400, 260), (400, 260)), "wait", "read"]

    calls.clear()
    manager.has_cached_presentation = lambda _display: False
    with pytest.raises(RuntimeError, match="Display"):
        runtime.capture_screenshot(output_path=None, include_image=False)
    assert "read" not in calls


def test_screenshot_coordinates_use_fractional_ui_scale_and_capture_geometry(document):
    document.presentation_metrics = PresentationMetrics(1.5, 1.0, Size(480, 300))
    widget = document.create_viewport3d()
    display = _Display("device", 200, 100, name="Game")
    widget.set_surface_host(display)
    widget.widget.layout(Rect(7.7, 13.2, 200.7, 100.1))
    # Model a tab clip that covers the left edge of the viewport.
    page = SimpleNamespace(bounds_in_document=Rect(31, 20, 200, 120))
    viewport = SimpleNamespace(
        name="Game View", handle=7, enabled=True, depth=3, input_mode="simple", scene=None,
        rect=(0.1, 0.1, 0.4, 0.6), pixel_rect=(20, 10, 80, 60),
        render_target=SimpleNamespace(index=4, generation=1, name="Game Target", alive=True),
    )
    display.viewports.append(viewport)
    workspace = SimpleNamespace(selected_display_presentation=lambda: (display, widget, page))
    host = SimpleNamespace(
        document=document,
        capture_screenshot=lambda **_kwargs: {"width": 480, "height": 300},
    )
    runtime = EditorRuntimeAutomation(None, lambda: None, None, workspace, host, "windowed")
    shot = runtime.capture_screenshot(output_path=None, include_image=False)
    assert shot["window"]["ui_scale"] == 1.5
    assert shot["window"]["logical_size"] == [320, 200]
    assert shot["display"]["screenshot_rect"] == [12, 20, 300, 150]
    captured, = shot["display"]["viewports"]
    assert captured["screenshot_rect"] == [42, 35, 120, 90]
    assert captured["screenshot_clip_rect"] == [47, 35, 115, 90]

    point = {"capture_id": shot["capture_id"], "x": 72, "y": 80}
    assert runtime._screenshot_position(display, viewport, point) == (20, 30)
    with pytest.raises(ValueError, match="outside"):
        runtime._screenshot_position(display, viewport, {**point, "x": 44})
    viewport.pixel_rect = (20, 10, 79, 60)
    with pytest.raises(ValueError, match="geometry changed"):
        runtime._screenshot_position(display, viewport, point)
    runtime.capture_screenshot(output_path=None, include_image=False)
    with pytest.raises(ValueError, match="stale"):
        runtime._screenshot_position(display, viewport, point)


def test_native_display_workspace_owns_tabs_input_and_display_cleanup(monkeypatch, text_document):
    import termin.display
    import termin.editor_native.display_workspace as workspace_module

    document = text_document
    parent = document.create_vstack("workspace-parent")
    editor_display = SimpleNamespace(name="Editor", handle=(1, 1))
    editor = Mock(display=editor_display)
    editor.attachment.viewport._viewport_handle.return_value = (1, 1)
    monkeypatch.setattr(workspace_module.NativeEditorViewport, "create", Mock(return_value=editor))
    monkeypatch.setattr(termin.display, "Display", _Display)
    first, second = Mock(), Mock()
    inputs = Mock(side_effect=[first, second])
    monkeypatch.setattr(termin.display, "BasicDisplayInputManager", inputs)
    manager = Mock()
    render = Mock()
    workspace = NativeDisplayWorkspace.create(
        document, parent, device="device", rendering_manager=manager, scene="scene",
        request_render=render, request_ui_render=render,
    )

    assert workspace.tabs.page_count == 1
    assert editor_display.enabled is True
    display = workspace.create_display()
    assert display.name == "Display 0"
    assert workspace.tabs.page_count == 2
    # Display factories are also used during scene restoration; creating a
    # display must not move focus away from the editor page.
    assert workspace.tabs.selected_index == 0
    assert display.enabled is False
    manager.add_display.assert_called_once_with(display, "Display 0")

    selections = []
    workspace.on_display_selected = selections.append
    assert workspace.select_display(editor_display)
    assert workspace.select_display(display)
    assert selections == [display]
    assert editor_display.enabled is False
    assert display.enabled is True

    second_display = workspace.create_display()
    assert workspace.tabs.selected_index == 1
    assert second_display.enabled is False
    workspace.set_render_only_active_display(False)
    assert all(candidate.enabled for candidate in workspace.displays)
    workspace.set_render_only_active_display(True)
    assert editor_display.enabled is False
    assert display.enabled is True
    assert second_display.enabled is False
    viewport = SimpleNamespace(_viewport_handle=lambda: (7, 3))
    display.add_viewport(viewport)
    workspace.configure_viewport_input(display, viewport)
    assert workspace.can_move_viewport(viewport)
    workspace.move_viewport(viewport, display, second_display)
    manager.unregister_viewport_attachment.assert_called_once_with(viewport)
    manager.register_viewport_attachment.assert_called_once_with(second_display, viewport)
    assert viewport not in display.viewports and viewport in second_display.viewports
    assert inputs.call_args_list == [call(display.handle), call(second_display.handle)]
    first.add_viewport.assert_called_once_with(7, 3)
    first.remove_viewport.assert_called_once_with(7, 3)
    second.add_viewport.assert_called_once_with(7, 3)

    assert workspace.remove_display(display)
    assert workspace.remove_display(second_display)
    assert workspace.tabs.page_count == 1
    assert manager.remove_display.call_args_list == [call(display), call(second_display)]
    assert display.destroyed and second_display.destroyed
    first.close.assert_called_once_with()
    second.close.assert_called_once_with()

    workspace.close()
    workspace.close()
    editor.close.assert_called_once_with()
    render.assert_called()
    workspace_ref = weakref.ref(workspace)
    del workspace
    gc.collect()
    assert workspace_ref() is None

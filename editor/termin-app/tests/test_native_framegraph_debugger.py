from unittest.mock import Mock

import pytest

from termin.editor_core.framegraph_debugger_service import EditorFramegraphDebuggerService
from termin.editor_native.framegraph_debugger import (
    build_native_framegraph_debugger,
    connect_framegraph_debugger_command,
)
from termin.render_framework import RenderPipeline
from termin.render_passes import ColorPass


@pytest.fixture
def service(engine):
    service = EditorFramegraphDebuggerService(rendering_manager=engine.rendering_manager)
    yield service
    service.close()


@pytest.fixture
def debugger(service, editor_windows, request_ui_render):
    debugger = build_native_framegraph_debugger(
        editor_windows, service.debugger, request_render=request_ui_render,
    )
    yield debugger
    debugger.close()
    assert debugger.view.closed and not debugger.document.valid


def test_local_debugger_repaints_only_its_window_after_a_frame(debugger, debug_menu, request_ui_render):
    shell, activate = debug_menu
    activate(shell.framegraph_debugger_command, connect_framegraph_debugger_command, debugger)
    window = debugger.window
    window.content.window.set_always_on_top.assert_called_once_with(True)
    assert debugger.view.active and debugger.view.state_status_text == "Unbound"
    assert debugger.document.root_count == 1
    assert not debugger.needs_polling and not debugger.show()
    request_ui_render.assert_called()

    repaint = window.content.adapter.request_repaint
    request_ui_render.reset_mock()
    repaint.reset_mock()
    assert not debugger.update(frame_completed=False)
    repaint.assert_not_called()
    assert debugger.update(frame_completed=True)
    repaint.assert_called()
    request_ui_render.assert_not_called()

    debugger.dismiss()
    assert window.closed and not debugger.view.active
    assert not debugger.update()
    assert debugger.show() and debugger.view.active
    assert debugger.document.root_count == 1


def test_remote_preview_uses_window_context_without_requesting_scene_frames(debugger, request_ui_render, monkeypatch):
    # Only the graphics device and remote transport are outside the headless host.
    view = Mock(wraps=debugger.view, using_remote=True)
    monkeypatch.setattr(debugger, "view", view)
    view.render_previews.side_effect = lambda context: debugger.request_render()
    view.refresh_depth.return_value = "Depth unavailable"
    assert not debugger.needs_polling
    debugger.show()
    assert debugger.needs_polling
    content = debugger.window.content
    before_paint = content.adapter.set_before_frame_callback.call_args.args[0]
    request_ui_render.reset_mock()
    content.adapter.request_repaint.reset_mock()
    before_paint()
    view.render_previews.assert_called_once_with(content.context)
    content.adapter.request_repaint.assert_called_once_with()
    request_ui_render.assert_not_called()
    assert debugger.refresh_depth() == "Depth unavailable"
    view.refresh_depth.assert_called_once_with(content.device)
    debugger.dismiss()
    assert not debugger.needs_polling


def test_show_resource_opens_debugger_on_the_service_target(viewport_display, engine, service, debugger):
    viewport, = viewport_display.viewports
    pipeline = RenderPipeline("Preview", _init_passes=[ColorPass(pass_name="Forward")])
    viewport.render_target.pipeline = pipeline
    engine.rendering_manager.add_editor_display(viewport_display)
    try:
        snapshot = service.inspect(target_index=0)
        resource = snapshot["resources"][0]
        assert debugger.show_resource(resource)
        assert debugger.window and debugger.view.active
        assert service.inspect()["debug_source_resource"] == resource
    finally:
        debugger.close()
        engine.rendering_manager.remove_editor_display(viewport_display)
        viewport.render_target.pipeline = None
        pipeline.destroy()


def test_service_rejects_missing_targets_before_inspection_or_capture(service):
    assert service.inspect()["targets"] == []
    for operation in (service.inspect, service.prepare_resource_capture, service.prepare_pass_symbol_capture):
        for index in (-1, 0):
            with pytest.raises(ValueError, match=f"target index {index}"):
                operation(target_index=index)
    assert not service.debugger.has_selection

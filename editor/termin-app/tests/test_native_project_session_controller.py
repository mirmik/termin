from threading import get_ident
from unittest.mock import Mock

import pytest

from termin.editor_native.project_session_controller import NativeProjectSessionController
from termin.gui_native import Rect
from termin.project_modules import runtime as modules


@pytest.mark.parametrize("prepared", [True, False], ids=["loaded", "build-failed"])
def test_startup_progress_closes_before_completion(
    text_document, request_ui_render, tmp_path, monkeypatch, prepared,
):
    controller = NativeProjectSessionController(
        document=text_document, viewport=lambda: Rect(0, 0, 800, 600), refresh_ui=request_ui_render,
        set_project_state=Mock(), rescan_file_resources=Mock(), set_project_browser_root=Mock(),
        get_init_script_editor=Mock(), resolve_termin_shaderc=Mock(), resolve_slangc=Mock(), get_render_engine=Mock(),
    )
    runtime = Mock(spec=modules.ProjectModulesRuntime, last_error="compiler failed")
    runtime.records.return_value = []
    monkeypatch.setattr(modules, "get_project_modules_runtime", lambda: runtime)
    listeners = []
    runtime.add_build_output_listener.side_effect = listeners.append
    runtime.remove_build_output_listener.side_effect = listeners.remove

    frames = []
    steps = []
    caller = get_ident()

    def render():
        operation = controller.active_module_operation
        if operation and text_document.is_alive(operation.dialog.handle) and operation.dialog.open:
            frames.append((operation.current_line.text, operation.progress.value, operation.log_model.text))

    def prepare(*, project_root):
        operation = controller.active_module_operation
        steps.append(("prepare", project_root, get_ident(), operation.dialog.title, operation.status.text))
        output, = listeners
        output("demo", "Compiling")
        return prepared

    def load(project_root):
        steps.append(("load", project_root, get_ident()))
        return True

    def complete(success):
        steps.append(("complete", success, get_ident(), len(listeners),
                      text_document.overlay_count, text_document.live_widget_count))

    request_ui_render.side_effect = render
    runtime.prepare_module_artifacts.side_effect = prepare
    runtime.load_project.side_effect = load
    controller.load_project_modules(tmp_path, complete)

    expected = [("prepare", tmp_path, caller, "Load Project Modules", f"Loading project modules: {tmp_path.name}")]
    if prepared:
        expected.append(("load", tmp_path, caller))
    assert steps == [*expected, ("complete", prepared, caller, 0, 0, 0)]
    assert controller.active_module_operation is None
    line = "[demo] Compiling"
    assert any(current == log == line and progress > frames[0][1] for current, progress, log in frames)
    final = "Complete." if prepared else "Failed: compiler failed"
    assert frames[-1] == (final, 1 if prepared else 0, f"{line}\n{final}")

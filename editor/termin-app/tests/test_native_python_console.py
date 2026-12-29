from unittest.mock import Mock

from termin.editor_core.python_console_model import PythonConsoleController
from termin.editor_core.python_executor import EditorPythonExecutor
from termin.editor_native.automation import attach_editor_automation
from termin.editor_native.editor_session import EditorSession
from termin.editor_native.python_console import build_native_python_console
from termin.gui_native import EventResult, KeyCode, KeyEvent, KeyEventType, Rect


def test_console_executes_multiline_input_recovers_from_errors_and_clears(open_dialog, click_label):
    controller = PythonConsoleController(EditorPythonExecutor(lambda: {"answer": 42}))
    console = open_dialog(build_native_python_console, controller)
    console.input.text = "answer + 1"
    click_label("Run")
    assert ">>> answer + 1\n43" in console.output_model.text
    assert not console.input.text

    console.execute("1 / 0")
    assert "ZeroDivisionError" in console.output_model.text
    enter = KeyEvent()
    enter.type, enter.key = KeyEventType.Down, KeyCode.Enter
    for line in ("for i in range(2):", "    print(i)", ""):
        console.input.text = line
        assert console.input.widget.dispatch_key_event(enter) == EventResult.Handled
        assert console.prompt.text == ("..." if line else ">>>")
    assert "0\n1\n" in console.output_model.text
    console.execute("'console output ' * 60")
    console.root.layout(console.root.bounds)
    assert console.output.visual_line_count > len(console.output_model.lines)
    click_label("Clear")
    assert not console.output_model.text and console.prompt.text == ">>>"


def test_debug_command_selects_embedded_console(text_document, debug_menu, monkeypatch, request):
    monkeypatch.setenv("TERMIN_EDITOR_MCP", "0")
    shell, activate = debug_menu
    session = EditorSession()
    request.addfinalizer(session.close)
    request.addfinalizer(session.prepare_engine_shutdown)
    attach_editor_automation(
        session, document=text_document, shell=shell, debug_menu=shell.menu_route("debug"),
        viewport=lambda: Rect(0, 0, 1280, 720), request_editor_render=Mock(), scene_provider=Mock(),
        resource_manager=Mock(), is_play_mode=Mock(), get_selected_entity=Mock(),
        push_undo_command=Mock(), refresh_recipe_scene=Mock(), build_context=Mock(),
    )
    assert shell.bottom_tabs.selected_index == 0
    activate(shell.python_console_command)
    assert shell.bottom_tabs.selected_index == 2
    assert [child.stable_id for child in shell.python_console_host.children] == ["editor.python-console"]
    assert text_document.overlay_count == 0

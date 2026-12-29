import time
from concurrent.futures import ThreadPoolExecutor
from unittest.mock import Mock, call

import pytest

import termin.editor_core.mcp_server as mcp_server_module
from termin.editor_core.mcp_server import (
    EditorMcpConfig,
    EditorMcpServer,
    editor_mcp_enabled,
    load_editor_mcp_config,
)
from termin.editor_core.python_executor import EditorPythonExecutor
from termin.mcp import client


def _server(tmp_path, **namespace):
    return EditorMcpServer(
        EditorPythonExecutor(lambda: namespace),
        EditorMcpConfig("127.0.0.1", 0, "test-token", tmp_path / "session.json"),
    )


def test_editor_mcp_server_exposes_editor_tools(tmp_path, monkeypatch):
    project_path = tmp_path / "project"
    monkeypatch.setattr(mcp_server_module, "current_project_path", lambda: project_path)
    executor = EditorPythonExecutor(lambda: {"value": 41})
    config = EditorMcpConfig("127.0.0.1", 0, "test-token", tmp_path / "session.json")
    server = EditorMcpServer(executor, config)
    try:
        server.start()
    except PermissionError as exc:
        pytest.skip(f"local loopback listener is unavailable: {exc}")
    try:
        session = client.load_session(config.session_file)
        assert session["instance_id"] == server.instance_id
        assert session["project_path"] == str(project_path)
        assert session["sdk_root"]

        tools = client.call(session, "tools/list")["result"]["tools"]
        assert session["tools"] == [tool["name"] for tool in tools]
        assert sorted(session["tools"]) == sorted([
            "execute_python_script", "capture_editor_screenshot", "inspect_framegraph",
            "capture_framegraph_resource", "capture_framegraph_pass_symbol",
            "get_editor_state", "set_game_mode", "set_pause", "list_viewports",
            "viewport_input", "select_display",
        ])
        for tool in tools:
            if tool["name"].startswith(("capture_", "inspect_framegraph")):
                assert "flip_y" not in tool["inputSchema"]["properties"]

        # Exercise HTTP and the editor's main-thread queue together once.
        with ThreadPoolExecutor(max_workers=1) as pool:
            response = pool.submit(client.call, session, "tools/call", {
                "name": "execute_python_script",
                "arguments": {"script": "print(value + 1)", "timeout": 2.0},
            })
            deadline = time.monotonic() + 2.0
            while not response.done() and time.monotonic() < deadline:
                executor.process_pending()
                time.sleep(0.01)
            result = response.result(timeout=0.1)["result"]
        assert result["isError"] is False
        assert result["content"][0]["text"] == "42\n"
    finally:
        server.stop()


def test_editor_mcp_runtime_tools_forward_validated_arguments_and_return_state(tmp_path):
    runtime = Mock()
    runtime.get_editor_state.return_value = {"mode": "edit"}
    runtime.set_game_mode.return_value = {"mode": "play", "changed": True, "play_ready": False}
    runtime.set_pause.return_value = {"mode": "play", "error": "Play is not ready"}
    runtime.list_viewports.return_value = {"displays": [{"id": "display:5:1"}]}
    server = _server(tmp_path, editor_runtime_automation=runtime)

    def call(name, arguments=None):
        return server._handle_tool_call(1, {"name": name, "arguments": arguments})

    state = call("get_editor_state")["result"]["structuredContent"]
    assert state == {"ok": True, "mode": "edit", "editor_instance_id": server.instance_id}
    for bad in ({}, {"enabled": "false"}, {"enabled": True, "timeout": float("inf")}):
        assert call("set_game_mode", bad)["error"]["code"] == -32602
    runtime.set_game_mode.assert_not_called()
    result = call("set_game_mode", {"enabled": True})["result"]
    assert not result["isError"]
    assert result["structuredContent"]["mode"] == "play"
    assert not result["structuredContent"]["play_ready"]
    runtime.set_game_mode.assert_called_once_with(True)
    rejected = call("set_pause", {"paused": True})["result"]
    assert rejected["isError"]
    assert rejected["structuredContent"]["mode"] == "play"
    runtime.set_pause.assert_called_once_with(True)
    assert call("list_viewports")["result"]["structuredContent"]["displays"] == [{"id": "display:5:1"}]

    event = {"type": "mouse_button", "space": "pixels", "x": 7, "y": 2, "button": "left", "action": "press"}
    input_args = {"editor_instance_id": server.instance_id, "viewport_id": "viewport:1234", "event": event}
    for bad in (
        {**event, "x": True},
        {**event, "y": float("inf")},
        {**event, "action": "repeat"},
        {**event, "click_count": 2**32},
        {**event, "scancode": 3},
        {**event, "space": "screenshot"},
        {**event, "capture_id": "unused"},
        {"type": "scroll", "dx": 0, "dy": 1},
    ):
        assert call("viewport_input", {**input_args, "event": bad})["error"]["code"] == -32602
    wrong_session = call("viewport_input", {**input_args, "editor_instance_id": "other"})["result"]
    assert wrong_session["isError"]
    assert not wrong_session["structuredContent"]["dispatched"]
    runtime.viewport_input.assert_not_called()

    runtime.viewport_input.return_value = {"dispatched": True, "handled": False}
    delivered = call("viewport_input", input_args)["result"]
    assert not delivered["isError"]
    assert delivered["structuredContent"]["dispatched"]
    assert not delivered["structuredContent"]["handled"]
    runtime.viewport_input.assert_called_once_with("viewport:1234", {**event, "mods": 0, "click_count": 1})
    screenshot_event = {**event, "space": "screenshot", "capture_id": "shot-1"}
    assert not call("viewport_input", {**input_args, "event": screenshot_event})["result"]["isError"]
    runtime.viewport_input.assert_called_with(
        "viewport:1234", {**screenshot_event, "mods": 0, "click_count": 1},
    )

    select_args = {"editor_instance_id": server.instance_id, "display_id": "display:5:1"}
    assert call("select_display", {**select_args, "editor_instance_id": "other"})["result"]["isError"]
    runtime.select_display.assert_not_called()
    runtime.select_display.return_value = {"active_display_id": "display:5:1", "changed": True}
    assert call("select_display", select_args)["result"]["structuredContent"]["changed"]
    runtime.select_display.assert_called_once_with("display:5:1")


def _tool_result(server, name, **arguments):
    response = server._handle_tool_call(1, {"name": name, "arguments": arguments})
    result = response["result"]
    assert result["isError"] is False, result
    assert result["structuredContent"]["ok"] is True
    return result


def _assert_image(result, path, caption):
    assert result["content"] == [
        {"type": "text", "text": caption},
        {"type": "image", "data": "ZmFrZQ==", "mimeType": "image/png"},
    ]
    assert result["structuredContent"]["path"] == path


def test_editor_mcp_server_captures_screenshot_tool(tmp_path):
    path = "/tmp/editor-shot.png"
    capture = Mock(return_value={
        "path": path, "width": 320, "height": 200, "mime_type": "image/png",
        "base64": "ZmFrZQ==", "capture_id": "shot-1",
    })
    server = _server(tmp_path, capture_editor_screenshot=capture)
    result = _tool_result(server, "capture_editor_screenshot", path=path, include_image=True)

    capture.assert_called_once_with(output_path=path, include_image=True)
    _assert_image(result, path, f"Captured editor screenshot: {path} (320x200)")
    assert result["structuredContent"]["capture_id"] == "shot-1"
    assert result["structuredContent"]["editor_instance_id"] == server.instance_id


@pytest.mark.parametrize(
    ("tool", "arguments", "prepare", "caption"),
    [
        (
            "capture_framegraph_resource",
            {"resource": "ColorPass_3_output_res", "channel_mode": 2, "highlight_hdr": True},
            call.prepare_resource_capture(
                target_index=1, resource_name="ColorPass_3_output_res", channel_mode=2, highlight_hdr=True,
            ),
            "resource 'ColorPass_3_output_res'",
        ),
        (
            "capture_framegraph_pass_symbol",
            {"pass_index": 4, "pass_name": "Color", "symbol": "Cube", "symbol_index": 2},
            call.prepare_pass_symbol_capture(
                target_index=1, pass_index=4, pass_name="Color", symbol="Cube", symbol_index=2,
            ),
            "pass symbol 'Color/Cube'",
        ),
    ],
    ids=["resource", "pass-symbol"],
)
def test_editor_mcp_server_captures_framegraph(tmp_path, tool, arguments, prepare, caption):
    path = "/tmp/framegraph.png"
    debugger = Mock()
    debugger.prepare_resource_capture.return_value = {"target_index": 1}
    debugger.prepare_pass_symbol_capture.return_value = {
        "pass_index": 4, "pass_name": "Color", "symbol": "Cube", "symbol_index": 2,
    }
    debugger.export_capture.return_value = {
        "ready": True, "path": path, "width": 128, "height": 64,
        "mime_type": "image/png", "base64": "ZmFrZQ==", "resource": arguments.get("resource", ""),
    }
    result = _tool_result(
        _server(tmp_path, framegraph_debugger=debugger), tool,
        target_index=1, path=path, include_image=True, timeout=2.0, **arguments,
    )

    assert debugger.method_calls == [
        prepare, call.export_capture(output_path=path, include_image=True, capture_kind="main"),
    ]
    _assert_image(result, path, f"Captured framegraph {caption}: {path} (128x64)")
    assert result["structuredContent"]["ready"] is True
    if "symbol" in arguments:
        assert result["structuredContent"]["pass_index"] == 4
        assert result["structuredContent"]["symbol_index"] == 2


def test_editor_mcp_server_inspects_framegraph_tool(tmp_path):
    debugger = Mock()
    debugger.inspect.return_value = {
        "targets": [{"index": 2, "label": "Editor / Viewport 0"}],
        "resources": ["hdr", "ldr"],
        "passes": [{"name": "Color", "internal_symbols": ["after_color"]}],
    }
    result = _tool_result(
        _server(tmp_path, framegraph_debugger=debugger), "inspect_framegraph",
        target_index=2, include_pass_json=True,
    )
    debugger.inspect.assert_called_once_with(target_index=2, include_pass_json=True)
    assert result["structuredContent"] == {"ok": True, **debugger.inspect.return_value}


@pytest.mark.parametrize(("env", "enabled"), [(None, True), ("0", False)])
def test_editor_mcp_enabled_uses_settings_unless_overridden(monkeypatch, env, enabled):
    from termin.editor_core.settings import EditorSettings

    settings = Mock()
    settings.get_mcp_server_enabled.return_value = True
    monkeypatch.setattr(EditorSettings, "instance", lambda: settings)
    if env is None:
        monkeypatch.delenv("TERMIN_EDITOR_MCP", raising=False)
    else:
        monkeypatch.setenv("TERMIN_EDITOR_MCP", env)
    assert editor_mcp_enabled() is enabled


def test_editor_mcp_config_recovers_from_invalid_port_and_blank_token(monkeypatch, tmp_path):
    monkeypatch.setenv("TERMIN_EDITOR_MCP_PORT", "invalid")
    monkeypatch.setenv("TERMIN_EDITOR_MCP_TOKEN", " ")
    monkeypatch.delenv("TERMIN_EDITOR_MCP_SESSION_FILE", raising=False)
    expected_session = tmp_path / "registry" / "instance.json"
    monkeypatch.setattr(
        mcp_server_module,
        "new_sdk_session_file",
        lambda runtime_name: expected_session,
    )

    config = load_editor_mcp_config()

    assert config.port == 0
    assert config.token
    assert config.token.strip()
    assert config.session_file == expected_session

    monkeypatch.setenv("TERMIN_EDITOR_MCP_PORT", "0")
    config = load_editor_mcp_config()
    assert config.port == 0


def test_editor_mcp_config_preserves_explicit_agent_session(monkeypatch, tmp_path):
    session_file = tmp_path / "agent" / "editor-session.json"
    monkeypatch.setenv("TERMIN_EDITOR_MCP_SESSION_FILE", str(session_file))
    monkeypatch.setenv("TERMIN_EDITOR_MCP_PORT", "0")

    config = load_editor_mcp_config()

    assert config.session_file == session_file
    assert config.port == 0

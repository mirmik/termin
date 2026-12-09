"""UI-neutral MCP tools for a running editor process."""

from __future__ import annotations

import json
import math
import os
import time

from termin.base import log

from termin.editor_core.mcp_contract import (
    EDITOR_RUNTIME_TOOL_ARGUMENTS,
    SELECT_DISPLAY_TOOL,
    VIEWPORT_INPUT_EVENT_TYPES,
    VIEWPORT_INPUT_TOOL,
    editor_mcp_tool_schemas,
    viewport_input_event_properties,
)
from termin.editor_core.project_context import current_project_path
from termin.editor_core.python_executor import (
    EditorPythonExecutor,
)
from termin.mcp.server import TerminMcpConfig, TerminMcpServer, create_secure_mcp_config
from termin.mcp.session import canonical_sdk_root, new_sdk_session_file


EditorMcpConfig = TerminMcpConfig


def _validate_viewport_input_event(event: object) -> dict:
    if not isinstance(event, dict) or event.get("type") not in VIEWPORT_INPUT_EVENT_TYPES:
        raise ValueError("event.type must be mouse_move, mouse_button, scroll or key")
    event_type = event["type"]
    fields = viewport_input_event_properties(event_type)
    result = {"type": event_type}
    if "space" in fields and event.get("space") == "screenshot":
        capture_id = event.get("capture_id")
        if not isinstance(capture_id, str) or not capture_id:
            raise ValueError("screenshot coordinates require a nonempty capture_id")
        result["capture_id"] = capture_id
    if event.keys() - fields.keys() - result.keys():
        raise ValueError(f"Unexpected fields in {event_type} event")
    for name, spec in fields.items():
        if name in event:
            value = event[name]
        elif "default" in spec:
            value = spec["default"]
        else:
            raise ValueError(f"{event_type} requires {name}")
        if "enum" in spec:
            valid = value in spec["enum"]
        elif spec["type"] == "integer":
            valid = type(value) is int and spec["minimum"] <= value <= spec["maximum"]
        else:
            try:
                valid = type(value) in (int, float) and math.isfinite(value) and value >= spec.get("minimum", -math.inf)
            except OverflowError:
                valid = False
        if not valid:
            raise ValueError(f"Invalid {event_type}.{name}")
        result[name] = value
    return result


class EditorMcpServer(TerminMcpServer):
    def __init__(self, executor: EditorPythonExecutor, config: EditorMcpConfig) -> None:
        super().__init__(
            executor,
            config,
            log_prefix="EditorMCP",
            server_name="termin-editor",
            server_version="TerminEditorMCP/0.1",
            thread_name="termin-editor-mcp",
        )

    def _session_payload(self) -> dict[str, object]:
        payload = super()._session_payload()
        project_path = current_project_path()
        payload["project_path"] = str(project_path) if project_path is not None else None
        payload["sdk_root"] = str(canonical_sdk_root())
        return payload

    def _handle_tool_call(
        self,
        request_id: object,
        params: object,
    ) -> dict[str, object]:
        if not isinstance(params, dict):
            return self._rpc_error(request_id, -32602, "Invalid params")
        name = params.get("name")
        if isinstance(name, str) and name in EDITOR_RUNTIME_TOOL_ARGUMENTS:
            return self._handle_editor_runtime_tool_call(request_id, name, params.get("arguments"))
        if name in (VIEWPORT_INPUT_TOOL, SELECT_DISPLAY_TOOL):
            return self._handle_addressed_runtime_tool_call(request_id, name, params.get("arguments"))
        if name == "capture_editor_screenshot":
            return self._handle_screenshot_tool_call(request_id, params)
        if name == "inspect_framegraph":
            return self._handle_framegraph_tool_call(request_id, params)
        if name == "capture_framegraph_resource":
            return self._handle_framegraph_capture_tool_call(request_id, params)
        if name == "capture_framegraph_pass_symbol":
            return self._handle_framegraph_pass_symbol_capture_tool_call(
                request_id,
                params,
            )
        return super()._handle_tool_call(request_id, params)

    def _handle_editor_runtime_tool_call(
        self, request_id: object, name: str, arguments: object,
    ) -> dict[str, object]:
        if arguments is None:
            arguments = {}
        if not isinstance(arguments, dict):
            return self._rpc_error(request_id, -32602, "Tool arguments must be an object")

        argument = EDITOR_RUNTIME_TOOL_ARGUMENTS[name]
        allowed = {"timeout"} if argument is None else {"timeout", argument}
        if arguments.keys() - allowed:
            return self._rpc_error(request_id, -32602, "Unexpected tool arguments")
        positional = ()
        if argument is not None:
            value = arguments.get(argument)
            if type(value) is not bool:
                return self._rpc_error(request_id, -32602, f"{argument} must be a boolean")
            positional = (value,)

        return self._run_editor_runtime_tool(request_id, name, positional, arguments)

    def _handle_addressed_runtime_tool_call(
        self, request_id: object, name: str, arguments: object,
    ) -> dict[str, object]:
        if not isinstance(arguments, dict):
            return self._rpc_error(request_id, -32602, "Tool arguments must be an object")
        sends_input = name == VIEWPORT_INPUT_TOOL
        target_field = "viewport_id" if sends_input else "display_id"
        allowed = {"timeout", "editor_instance_id", target_field}
        if sends_input:
            allowed.add("event")
        if arguments.keys() - allowed:
            return self._rpc_error(request_id, -32602, "Unexpected tool arguments")
        instance_id = arguments.get("editor_instance_id")
        target_id = arguments.get(target_field)
        if not isinstance(instance_id, str) or not instance_id or not isinstance(target_id, str) or not target_id:
            return self._rpc_error(request_id, -32602, f"editor_instance_id and {target_field} must be nonempty strings")
        positional = (target_id,)
        if sends_input:
            try:
                positional += (_validate_viewport_input_event(arguments.get("event")),)
            except ValueError as exc:
                return self._rpc_error(request_id, -32602, str(exc))
        if instance_id != self.instance_id:
            status = {"dispatched": False, "handled": None} if sends_input else {"changed": False}
            return self._editor_runtime_tool_result(request_id, name, {
                target_field: target_id,
                **status,
                "error": "editor_instance_id does not match the running editor; call list_viewports again",
            })
        return self._run_editor_runtime_tool(request_id, name, positional, arguments)

    def _run_editor_runtime_tool(
        self, request_id: object, name: str, positional: tuple, arguments: dict,
    ) -> dict[str, object]:
        seconds = arguments.get("timeout", 30.0)
        try:
            timeout = float(seconds) if type(seconds) in (int, float) else math.nan
        except OverflowError:
            timeout = math.inf
        if not math.isfinite(timeout) or timeout <= 0:
            return self._rpc_error(request_id, -32602, "timeout must be a positive finite number")

        marker = "__TERMIN_MCP_EDITOR_RUNTIME_RESULT__"
        result = self._execute_json_marker_script(
            "import json\n"
            f"print({marker!r} + json.dumps(editor_runtime_automation.{name}(*{positional!r}), ensure_ascii=False))",
            marker=marker,
            timeout=timeout,
            error_label=name,
        )
        return self._editor_runtime_tool_result(request_id, name, result)

    def _editor_runtime_tool_result(self, request_id: object, name: str, result: dict) -> dict[str, object]:
        result["editor_instance_id"] = self.instance_id
        if "error" in result:
            result["ok"] = False
            log.error(f"[EditorMCP] {name}: {result['error']}")
        return self._rpc_result(request_id, {
            "content": [{"type": "text", "text": json.dumps(result, indent=2, ensure_ascii=False)}],
            "isError": not result["ok"],
            "structuredContent": result,
        })

    def _handle_framegraph_tool_call(
        self,
        request_id: object,
        params: dict[str, object],
    ) -> dict[str, object]:
        arguments = params.get("arguments")
        if arguments is None:
            arguments = {}
        if not isinstance(arguments, dict):
            return self._rpc_error(request_id, -32602, "Tool arguments must be an object")

        target_index = arguments.get("target_index")
        if target_index is not None:
            try:
                target_index = int(target_index)
            except (TypeError, ValueError):
                return self._rpc_error(request_id, -32602, "target_index must be an integer")
        include_pass_json = bool(arguments.get("include_pass_json", False))
        timeout = float(arguments.get("timeout", 30.0))

        result = self._inspect_framegraph(
            target_index=target_index,
            include_pass_json=include_pass_json,
            timeout=timeout,
        )
        if not result.get("ok", False):
            error = str(result.get("error", "Framegraph inspection failed"))
            return self._rpc_result(
                request_id,
                {
                    "content": [{"type": "text", "text": error}],
                    "isError": True,
                    "structuredContent": result,
                },
            )

        text = json.dumps(result, indent=2, ensure_ascii=False)
        return self._rpc_result(
            request_id,
            {
                "content": [{"type": "text", "text": text}],
                "isError": False,
                "structuredContent": result,
            },
        )

    def _handle_framegraph_capture_tool_call(
        self,
        request_id: object,
        params: dict[str, object],
    ) -> dict[str, object]:
        arguments = params.get("arguments")
        if arguments is None:
            arguments = {}
        if not isinstance(arguments, dict):
            return self._rpc_error(request_id, -32602, "Tool arguments must be an object")

        target_index = arguments.get("target_index")
        if target_index is not None:
            try:
                target_index = int(target_index)
            except (TypeError, ValueError):
                return self._rpc_error(request_id, -32602, "target_index must be an integer")

        resource_name = arguments.get("resource")
        if resource_name is not None and not isinstance(resource_name, str):
            return self._rpc_error(request_id, -32602, "resource must be a string")

        output_path = arguments.get("path")
        if output_path is not None and not isinstance(output_path, str):
            return self._rpc_error(request_id, -32602, "path must be a string")

        capture_kind = str(arguments.get("capture_kind", "main"))
        include_image = bool(arguments.get("include_image", False))
        highlight_hdr = bool(arguments.get("highlight_hdr", False))
        channel_mode = int(arguments.get("channel_mode", 0))
        timeout = float(arguments.get("timeout", 30.0))

        result = self._capture_framegraph_resource(
            target_index=target_index,
            resource_name=resource_name,
            output_path=output_path,
            include_image=include_image,
            capture_kind=capture_kind,
            channel_mode=channel_mode,
            highlight_hdr=highlight_hdr,
            timeout=timeout,
        )
        if not result.get("ok", False):
            error = str(result.get("error", "Framegraph capture failed"))
            return self._rpc_result(
                request_id,
                {
                    "content": [{"type": "text", "text": error}],
                    "isError": True,
                    "structuredContent": result,
                },
            )

        path = str(result.get("path", ""))
        width = int(result.get("width", 0))
        height = int(result.get("height", 0))
        resource = str(result.get("resource", ""))
        content: list[dict[str, object]] = [
            {
                "type": "text",
                "text": (f"Captured framegraph resource '{resource}': {path} ({width}x{height})"),
            }
        ]
        image_data = result.get("base64")
        if isinstance(image_data, str):
            content.append(
                {
                    "type": "image",
                    "data": image_data,
                    "mimeType": str(result.get("mime_type", "image/png")),
                }
            )
        return self._rpc_result(
            request_id,
            {
                "content": content,
                "isError": False,
                "structuredContent": result,
            },
        )

    def _handle_framegraph_pass_symbol_capture_tool_call(
        self,
        request_id: object,
        params: dict[str, object],
    ) -> dict[str, object]:
        arguments = params.get("arguments")
        if arguments is None:
            arguments = {}
        if not isinstance(arguments, dict):
            return self._rpc_error(request_id, -32602, "Tool arguments must be an object")

        target_index = arguments.get("target_index")
        if target_index is not None:
            try:
                target_index = int(target_index)
            except (TypeError, ValueError):
                return self._rpc_error(request_id, -32602, "target_index must be an integer")

        pass_index = arguments.get("pass_index")
        if pass_index is not None:
            try:
                pass_index = int(pass_index)
            except (TypeError, ValueError):
                return self._rpc_error(request_id, -32602, "pass_index must be an integer")

        pass_name = arguments.get("pass_name")
        if pass_name is not None and not isinstance(pass_name, str):
            return self._rpc_error(request_id, -32602, "pass_name must be a string")

        symbol_index = arguments.get("symbol_index")
        if symbol_index is not None:
            try:
                symbol_index = int(symbol_index)
            except (TypeError, ValueError):
                return self._rpc_error(request_id, -32602, "symbol_index must be an integer")

        symbol = arguments.get("symbol")
        if symbol is not None and not isinstance(symbol, str):
            return self._rpc_error(request_id, -32602, "symbol must be a string")

        output_path = arguments.get("path")
        if output_path is not None and not isinstance(output_path, str):
            return self._rpc_error(request_id, -32602, "path must be a string")

        capture_kind = str(arguments.get("capture_kind", "main"))
        include_image = bool(arguments.get("include_image", False))
        timeout = float(arguments.get("timeout", 30.0))

        result = self._capture_framegraph_pass_symbol(
            target_index=target_index,
            pass_index=pass_index,
            pass_name=pass_name,
            symbol=symbol,
            symbol_index=symbol_index,
            output_path=output_path,
            include_image=include_image,
            capture_kind=capture_kind,
            timeout=timeout,
        )
        if not result.get("ok", False):
            error = str(result.get("error", "Framegraph pass symbol capture failed"))
            return self._rpc_result(
                request_id,
                {
                    "content": [{"type": "text", "text": error}],
                    "isError": True,
                    "structuredContent": result,
                },
            )

        path = str(result.get("path", ""))
        width = int(result.get("width", 0))
        height = int(result.get("height", 0))
        pass_label = str(result.get("pass_name", ""))
        symbol_label = str(result.get("symbol", ""))
        content: list[dict[str, object]] = [
            {
                "type": "text",
                "text": (f"Captured framegraph pass symbol '{pass_label}/{symbol_label}': {path} ({width}x{height})"),
            }
        ]
        image_data = result.get("base64")
        if isinstance(image_data, str):
            content.append(
                {
                    "type": "image",
                    "data": image_data,
                    "mimeType": str(result.get("mime_type", "image/png")),
                }
            )
        return self._rpc_result(
            request_id,
            {
                "content": content,
                "isError": False,
                "structuredContent": result,
            },
        )

    def _handle_screenshot_tool_call(
        self,
        request_id: object,
        params: dict[str, object],
    ) -> dict[str, object]:
        arguments = params.get("arguments")
        if arguments is None:
            arguments = {}
        if not isinstance(arguments, dict):
            return self._rpc_error(request_id, -32602, "Tool arguments must be an object")

        timeout = float(arguments.get("timeout", 30.0))
        output_path = arguments.get("path")
        if output_path is not None and not isinstance(output_path, str):
            return self._rpc_error(request_id, -32602, "Screenshot path must be a string")
        include_image = bool(arguments.get("include_image", False))

        result = self._capture_editor_screenshot(
            output_path=output_path,
            include_image=include_image,
            timeout=timeout,
        )
        if not result.get("ok", False):
            error = str(result.get("error", "Screenshot capture failed"))
            return self._rpc_result(
                request_id,
                {
                    "content": [{"type": "text", "text": error}],
                    "isError": True,
                    "structuredContent": result,
                },
            )

        path = str(result.get("path", ""))
        width = int(result.get("width", 0))
        height = int(result.get("height", 0))
        content: list[dict[str, object]] = [
            {
                "type": "text",
                "text": f"Captured editor screenshot: {path} ({width}x{height})",
            }
        ]
        result["editor_instance_id"] = self.instance_id
        image_data = result.get("base64")
        if isinstance(image_data, str):
            content.append(
                {
                    "type": "image",
                    "data": image_data,
                    "mimeType": str(result.get("mime_type", "image/png")),
                }
            )
        return self._rpc_result(
            request_id,
            {
                "content": content,
                "isError": False,
                "structuredContent": result,
            },
        )

    def _inspect_framegraph(
        self,
        *,
        target_index: int | None,
        include_pass_json: bool,
        timeout: float,
    ) -> dict[str, object]:
        marker = "__TERMIN_MCP_FRAMEGRAPH_RESULT__"
        script = "\n".join(
            [
                "import json",
                "_termin_mcp_framegraph_result = framegraph_debugger.inspect(",
                f"    target_index={target_index!r},",
                f"    include_pass_json={include_pass_json!r},",
                ")",
                f"print({json.dumps(marker)} + json.dumps(_termin_mcp_framegraph_result, ensure_ascii=False))",
            ]
        )
        result = self._execute_python(script, timeout=timeout)
        if not result.ok:
            return {
                "ok": False,
                "output": result.output,
                "error": result.error or "Framegraph inspection script failed",
            }

        for line in result.output.splitlines():
            if not line.startswith(marker):
                continue
            try:
                payload = json.loads(line[len(marker) :])
            except json.JSONDecodeError as exc:
                return {
                    "ok": False,
                    "output": result.output,
                    "error": f"Invalid framegraph result JSON: {exc}",
                }
            if isinstance(payload, dict):
                payload["ok"] = True
                return payload
            return {
                "ok": False,
                "output": result.output,
                "error": "Framegraph result payload is not an object",
            }

        return {
            "ok": False,
            "output": result.output,
            "error": "Framegraph result marker not found",
        }

    def _capture_framegraph_resource(
        self,
        *,
        target_index: int | None,
        resource_name: str | None,
        output_path: str | None,
        include_image: bool,
        capture_kind: str,
        channel_mode: int,
        highlight_hdr: bool,
        timeout: float,
    ) -> dict[str, object]:
        prepare = self._prepare_framegraph_resource_capture(
            target_index=target_index,
            resource_name=resource_name,
            channel_mode=channel_mode,
            highlight_hdr=highlight_hdr,
            timeout=min(timeout, 5.0),
        )
        if not prepare.get("ok", False):
            return prepare

        deadline = time.monotonic() + timeout
        last_result: dict[str, object] | None = None
        while time.monotonic() < deadline:
            result = self._export_framegraph_resource_capture(
                output_path=output_path,
                include_image=include_image,
                capture_kind=capture_kind,
                timeout=min(max(deadline - time.monotonic(), 0.1), 5.0),
            )
            last_result = result
            if not result.get("ok", False):
                return result
            if result.get("ready", False):
                return result
            time.sleep(0.05)

        payload: dict[str, object] = {
            "ok": False,
            "error": "Timed out waiting for framegraph capture",
            "prepare": prepare,
        }
        if last_result is not None:
            payload["last_result"] = last_result
        return payload

    def _capture_framegraph_pass_symbol(
        self,
        *,
        target_index: int | None,
        pass_index: int | None,
        pass_name: str | None,
        symbol: str | None,
        symbol_index: int | None,
        output_path: str | None,
        include_image: bool,
        capture_kind: str,
        timeout: float,
    ) -> dict[str, object]:
        prepare = self._prepare_framegraph_pass_symbol_capture(
            target_index=target_index,
            pass_index=pass_index,
            pass_name=pass_name,
            symbol=symbol,
            symbol_index=symbol_index,
            timeout=min(timeout, 5.0),
        )
        if not prepare.get("ok", False):
            return prepare

        deadline = time.monotonic() + timeout
        last_result: dict[str, object] | None = None
        while time.monotonic() < deadline:
            result = self._export_framegraph_resource_capture(
                output_path=output_path,
                include_image=include_image,
                capture_kind=capture_kind,
                timeout=min(max(deadline - time.monotonic(), 0.1), 5.0),
            )
            last_result = result
            if not result.get("ok", False):
                return result
            if result.get("ready", False):
                merged = dict(result)
                for key in (
                    "pass_index",
                    "pass_name",
                    "pass_type",
                    "symbol",
                    "symbol_index",
                    "symbols",
                ):
                    merged[key] = prepare.get(key)
                return merged
            time.sleep(0.05)

        payload: dict[str, object] = {
            "ok": False,
            "error": "Timed out waiting for framegraph pass symbol capture",
            "prepare": prepare,
        }
        if last_result is not None:
            payload["last_result"] = last_result
        return payload

    def _prepare_framegraph_resource_capture(
        self,
        *,
        target_index: int | None,
        resource_name: str | None,
        channel_mode: int,
        highlight_hdr: bool,
        timeout: float,
    ) -> dict[str, object]:
        marker = "__TERMIN_MCP_FRAMEGRAPH_CAPTURE_PREPARE__"
        script = "\n".join(
            [
                "import json",
                "_termin_mcp_framegraph_capture_prepare = framegraph_debugger.prepare_resource_capture(",
                f"    target_index={target_index!r},",
                f"    resource_name={resource_name!r},",
                f"    channel_mode={channel_mode!r},",
                f"    highlight_hdr={highlight_hdr!r},",
                ")",
                (
                    f"print({json.dumps(marker)} + "
                    "json.dumps(_termin_mcp_framegraph_capture_prepare, ensure_ascii=False))"
                ),
            ]
        )
        return self._execute_json_marker_script(
            script,
            marker=marker,
            timeout=timeout,
            error_label="Framegraph capture prepare",
        )

    def _prepare_framegraph_pass_symbol_capture(
        self,
        *,
        target_index: int | None,
        pass_index: int | None,
        pass_name: str | None,
        symbol: str | None,
        symbol_index: int | None,
        timeout: float,
    ) -> dict[str, object]:
        marker = "__TERMIN_MCP_FRAMEGRAPH_PASS_SYMBOL_PREPARE__"
        script = "\n".join(
            [
                "import json",
                "_termin_mcp_framegraph_pass_symbol_prepare = framegraph_debugger.prepare_pass_symbol_capture(",
                f"    target_index={target_index!r},",
                f"    pass_index={pass_index!r},",
                f"    pass_name={pass_name!r},",
                f"    symbol={symbol!r},",
                f"    symbol_index={symbol_index!r},",
                ")",
                (
                    f"print({json.dumps(marker)} + "
                    "json.dumps(_termin_mcp_framegraph_pass_symbol_prepare, ensure_ascii=False))"
                ),
            ]
        )
        return self._execute_json_marker_script(
            script,
            marker=marker,
            timeout=timeout,
            error_label="Framegraph pass symbol capture prepare",
        )

    def _export_framegraph_resource_capture(
        self,
        *,
        output_path: str | None,
        include_image: bool,
        capture_kind: str,
        timeout: float,
    ) -> dict[str, object]:
        marker = "__TERMIN_MCP_FRAMEGRAPH_CAPTURE_EXPORT__"
        script = "\n".join(
            [
                "import json",
                "_termin_mcp_framegraph_capture_export = framegraph_debugger.export_capture(",
                f"    output_path={output_path!r},",
                f"    include_image={include_image!r},",
                f"    capture_kind={capture_kind!r},",
                ")",
                (
                    f"print({json.dumps(marker)} + "
                    "json.dumps(_termin_mcp_framegraph_capture_export, ensure_ascii=False))"
                ),
            ]
        )
        return self._execute_json_marker_script(
            script,
            marker=marker,
            timeout=timeout,
            error_label="Framegraph capture export",
        )

    def _execute_json_marker_script(
        self,
        script: str,
        *,
        marker: str,
        timeout: float,
        error_label: str,
    ) -> dict[str, object]:
        result = self._execute_python(script, timeout=timeout)
        if not result.ok:
            return {
                "ok": False,
                "output": result.output,
                "error": result.error or f"{error_label} script failed",
            }

        for line in result.output.splitlines():
            if not line.startswith(marker):
                continue
            try:
                payload = json.loads(line[len(marker) :])
            except json.JSONDecodeError as exc:
                return {
                    "ok": False,
                    "output": result.output,
                    "error": f"Invalid {error_label} result JSON: {exc}",
                }
            if isinstance(payload, dict):
                payload["ok"] = True
                return payload
            return {
                "ok": False,
                "output": result.output,
                "error": f"{error_label} result payload is not an object",
            }

        return {
            "ok": False,
            "output": result.output,
            "error": f"{error_label} result marker not found",
        }

    def _capture_editor_screenshot(
        self,
        *,
        output_path: str | None,
        include_image: bool,
        timeout: float,
    ) -> dict[str, object]:
        marker = "__TERMIN_MCP_SCREENSHOT_RESULT__"
        script = "\n".join(
            [
                "import json",
                "_termin_mcp_screenshot_result = capture_editor_screenshot(",
                f"    output_path={output_path!r},",
                f"    include_image={include_image!r},",
                ")",
                f"print({json.dumps(marker)} + json.dumps(_termin_mcp_screenshot_result, ensure_ascii=False))",
            ]
        )
        result = self._execute_python(script, timeout=timeout)
        if not result.ok:
            return {
                "ok": False,
                "output": result.output,
                "error": result.error or "Screenshot capture script failed",
            }

        for line in result.output.splitlines():
            if not line.startswith(marker):
                continue
            try:
                payload = json.loads(line[len(marker) :])
            except json.JSONDecodeError as exc:
                return {
                    "ok": False,
                    "output": result.output,
                    "error": f"Invalid screenshot result JSON: {exc}",
                }
            if isinstance(payload, dict):
                payload["ok"] = True
                return payload
            return {
                "ok": False,
                "output": result.output,
                "error": "Screenshot result payload is not an object",
            }

        return {
            "ok": False,
            "output": result.output,
            "error": "Screenshot result marker not found",
        }

    def _tool_schemas(self) -> list[dict[str, object]]:
        return editor_mcp_tool_schemas()


def editor_mcp_enabled() -> bool:
    value = os.environ.get("TERMIN_EDITOR_MCP")
    if value is not None:
        normalized = value.strip().lower()
        if normalized in {"1", "true", "yes", "on"}:
            return True
        if normalized in {"0", "false", "no", "off", ""}:
            return False
        log.warn(f"[EditorMCP] invalid TERMIN_EDITOR_MCP value '{value}', treating it as disabled")
        return False

    from termin.editor_core.settings import EditorSettings

    return EditorSettings.instance().get_mcp_server_enabled()


def load_editor_mcp_config() -> EditorMcpConfig:
    session_file = os.environ.get("TERMIN_EDITOR_MCP_SESSION_FILE")
    if session_file is None:
        session_file = new_sdk_session_file("editor")
    return create_secure_mcp_config(
        host=os.environ.get("TERMIN_EDITOR_MCP_HOST", "127.0.0.1"),
        port=os.environ.get("TERMIN_EDITOR_MCP_PORT", "0"),
        token=os.environ.get("TERMIN_EDITOR_MCP_TOKEN"),
        session_file=session_file,
        default_host="127.0.0.1",
        default_port=0,
        log_prefix="EditorMCP",
    )


def start_editor_mcp_server(executor: EditorPythonExecutor) -> EditorMcpServer | None:
    if not editor_mcp_enabled():
        return None
    server = EditorMcpServer(executor, load_editor_mcp_config())
    try:
        server.start()
    except OSError as exc:
        log.error(f"[EditorMCP] failed to start server: {exc}")
        return None
    return server

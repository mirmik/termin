"""Editor-specific MCP tool contract shared by the endpoint and stdio broker."""

from __future__ import annotations


EDITOR_RUNTIME_TOOL_ARGUMENTS = {
    "get_editor_state": None,
    "set_game_mode": "enabled",
    "set_pause": "paused",
    "list_viewports": None,
}

VIEWPORT_INPUT_TOOL = "viewport_input"
SELECT_DISPLAY_TOOL = "select_display"

_EDITOR_RUNTIME_TOOL_DESCRIPTIONS = {
    "get_editor_state": "Read the current Edit, Play or Pause state, active scene and selected Display.",
    "set_game_mode": (
        "Set Play mode by desired state. The result reports play_ready once the runtime scene is presented."
    ),
    "set_pause": "Pause or resume the active Play session by desired state.",
    "list_viewports": "List editor and runtime Displays with their viewport IDs and display-local pixel rectangles.",
}

def viewport_input_event_properties(event_type: str) -> dict[str, dict]:
    position = {
        "space": {"enum": ["pixels", "normalized", "screenshot"]},
        "x": {"type": "number", "minimum": 0},
        "y": {"type": "number", "minimum": 0},
    }
    modifiers = {"type": "integer", "minimum": 0, "maximum": 15, "default": 0}
    action = {"enum": ["press", "release"]}
    return {
        "mouse_move": position,
        "mouse_button": {
            **position,
            "button": {"enum": ["left", "right", "middle"]},
            "action": action,
            "mods": modifiers,
            "click_count": {"type": "integer", "minimum": 1, "maximum": 2**32 - 1, "default": 1},
        },
        "scroll": {
            **position,
            "dx": {"type": "number"},
            "dy": {"type": "number"},
            "mods": modifiers,
        },
        "key": {
            "key": {"type": "integer", "minimum": -1, "maximum": 2**31 - 1},
            "action": {"enum": ["press", "release", "repeat"]},
            "scancode": {"type": "integer", "minimum": 0, "maximum": 2**31 - 1, "default": 0},
            "mods": modifiers,
        },
    }[event_type]


VIEWPORT_INPUT_EVENT_TYPES = ("mouse_move", "mouse_button", "scroll", "key")


def _owner_thread_timeout_schema() -> dict:
    return {
        "type": "number",
        "exclusiveMinimum": 0,
        "description": "Seconds to wait for the owner thread to start the operation.",
        "default": 30,
    }


def _addressed_tool_schema(name: str, description: str, fields: dict[str, dict]) -> dict[str, object]:
    return {
        "name": name,
        "description": description,
        "inputSchema": {
            "type": "object",
            "properties": {
                "editor_instance_id": {"type": "string", "minLength": 1},
                **fields,
                "timeout": _owner_thread_timeout_schema(),
            },
            "required": ["editor_instance_id", *fields],
            "additionalProperties": False,
        },
    }


def _viewport_input_tool_schema() -> dict[str, object]:
    variants = []
    for event_type in VIEWPORT_INPUT_EVENT_TYPES:
        properties = viewport_input_event_properties(event_type)
        variant = {
            "type": "object",
            "properties": {"type": {"const": event_type}, **properties},
            "required": ["type", *(key for key, spec in properties.items() if "default" not in spec)],
            "additionalProperties": False,
        }
        if "space" in properties:
            variant["properties"]["capture_id"] = {"type": "string", "minLength": 1}
            variant.update({
                "if": {"properties": {"space": {"const": "screenshot"}}},
                "then": {"required": ["capture_id"]},
                "else": {"not": {"required": ["capture_id"]}},
            })
        variants.append(variant)
    return _addressed_tool_schema(
        VIEWPORT_INPUT_TOOL,
        "Send input to a runtime viewport during Play. Mouse coordinates may be viewport pixels, "
        "normalized [0, 1], or top-left screenshot pixels with a capture_id from capture_editor_screenshot.",
        {
            "viewport_id": {"type": "string", "minLength": 1},
            "event": {"type": "object", "oneOf": variants},
        },
    )


def editor_mcp_tool_schemas() -> list[dict[str, object]]:
    """Return a fresh copy of the editor tool schemas."""
    return [
        _execute_python_tool_schema(),
        _screenshot_tool_schema(),
        _framegraph_tool_schema(),
        _framegraph_capture_tool_schema(),
        _framegraph_pass_symbol_capture_tool_schema(),
        *(_editor_runtime_tool_schema(name, argument) for name, argument in EDITOR_RUNTIME_TOOL_ARGUMENTS.items()),
        _viewport_input_tool_schema(),
        _addressed_tool_schema(
            SELECT_DISPLAY_TOOL,
            "Select a Display tab by ID from list_viewports for editor screenshot capture.",
            {"display_id": {"type": "string", "minLength": 1}},
        ),
    ]


def _editor_runtime_tool_schema(name: str, argument: str | None) -> dict[str, object]:
    properties: dict[str, object] = {"timeout": _owner_thread_timeout_schema()}
    if argument is not None:
        properties[argument] = {"type": "boolean"}
    return {
        "name": name,
        "description": _EDITOR_RUNTIME_TOOL_DESCRIPTIONS[name],
        "inputSchema": {
            "type": "object",
            "properties": properties,
            "required": [argument] if argument is not None else [],
            "additionalProperties": False,
        },
    }


def _execute_python_tool_schema() -> dict[str, object]:
    return {
        "name": "execute_python_script",
        "description": "Execute a Python script inside the running Termin editor.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "script": {
                    "type": "string",
                    "description": "Python source code to execute in the editor namespace.",
                },
                "timeout": {
                    "type": "number",
                    "description": "Seconds to wait for the editor thread to run the script.",
                    "default": 30,
                },
            },
            "required": ["script"],
            "additionalProperties": False,
        },
    }


def _screenshot_tool_schema() -> dict[str, object]:
    return {
        "name": "capture_editor_screenshot",
        "description": "Capture the main editor UI as a PNG with a capture ID and its displayed viewport rectangles.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {
                    "type": "string",
                    "description": "Optional output PNG path. Defaults to /tmp/termin-editor-screenshots/.",
                },
                "include_image": {
                    "type": "boolean",
                    "description": "Return base64 PNG data as MCP image content.",
                    "default": False,
                },
                "timeout": {
                    "type": "number",
                    "description": "Seconds to wait for the editor thread to capture the screenshot.",
                    "default": 30,
                },
            },
            "additionalProperties": False,
        },
    }


def _framegraph_tool_schema() -> dict[str, object]:
    return {
        "name": "inspect_framegraph",
        "description": "Inspect the running native framegraph debugger without opening its dialog.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "target_index": {
                    "type": "integer",
                    "description": "Optional framegraph target index from the previous snapshot.",
                },
                "include_pass_json": {
                    "type": "boolean",
                    "description": "Include serialized pass data when available.",
                    "default": False,
                },
                "timeout": {
                    "type": "number",
                    "description": "Seconds to wait for the editor thread to inspect the framegraph.",
                    "default": 30,
                },
            },
            "additionalProperties": False,
        },
    }


def _framegraph_capture_tool_schema() -> dict[str, object]:
    return {
        "name": "capture_framegraph_resource",
        "description": (
            "Capture a resource from the next matching native framegraph execution and write it as a PNG image."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "target_index": {
                    "type": "integer",
                    "description": "Optional framegraph target index from inspect_framegraph.",
                },
                "resource": {
                    "type": "string",
                    "description": "Optional resource name. Defaults to the first capturable resource.",
                },
                "path": {
                    "type": "string",
                    "description": "Optional output PNG path. Defaults to /tmp/termin-framegraph-captures/.",
                },
                "include_image": {
                    "type": "boolean",
                    "description": "Return base64 PNG data as MCP image content.",
                    "default": False,
                },
                "capture_kind": {
                    "type": "string",
                    "description": "'main' for selected resource capture, or 'depth' for associated depth capture.",
                    "default": "main",
                },
                "channel_mode": {
                    "type": "integer",
                    "description": "Color preview channel: 0=RGBA, 1=R, 2=G, 3=B, 4=A.",
                    "default": 0,
                },
                "highlight_hdr": {
                    "type": "boolean",
                    "description": "Apply the framegraph debugger HDR highlight preview to color captures.",
                    "default": False,
                },
                "timeout": {
                    "type": "number",
                    "description": "Seconds to wait for a render frame to produce the capture.",
                    "default": 30,
                },
            },
            "additionalProperties": False,
        },
    }


def _framegraph_pass_symbol_capture_tool_schema() -> dict[str, object]:
    return {
        "name": "capture_framegraph_pass_symbol",
        "description": (
            "Capture the framebuffer state immediately after an internal "
            "symbol draw inside a framegraph pass and write it as PNG."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "target_index": {
                    "type": "integer",
                    "description": "Optional framegraph target index from inspect_framegraph.",
                },
                "pass_index": {
                    "type": "integer",
                    "description": "Pass index in the current pipeline from inspect_framegraph. Preferred over pass_name.",
                },
                "pass_name": {
                    "type": "string",
                    "description": "Pass name from inspect_framegraph. Must be unique unless pass_index is provided.",
                },
                "symbol": {
                    "type": "string",
                    "description": "Internal symbol/entity name. Defaults to the last symbol in the pass.",
                },
                "symbol_index": {
                    "type": "integer",
                    "description": "Index in the reported symbol list. Rendering matches by name, so repeated names cannot identify individual draws.",
                },
                "path": {
                    "type": "string",
                    "description": "Optional output PNG path. Defaults to /tmp/termin-framegraph-captures/.",
                },
                "include_image": {
                    "type": "boolean",
                    "description": "Return base64 PNG data as MCP image content.",
                    "default": False,
                },
                "capture_kind": {
                    "type": "string",
                    "description": "'main' for selected symbol capture, or 'depth' for associated depth capture.",
                    "default": "main",
                },
                "timeout": {
                    "type": "number",
                    "description": "Seconds to wait for a render frame to produce the capture.",
                    "default": 30,
                },
            },
            "additionalProperties": False,
        },
    }

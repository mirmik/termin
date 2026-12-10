---
name: termin-editor
description: Connect to Termin Editor MCP, inspect a live Termin scene, run a Play smoke test, send input to a game viewport, capture a screenshot, or diagnose a Termin framegraph.
---

# Work with the Termin Editor

## Select the project and session

Resolve `../../scripts/termin_agent.py` relative to this skill's directory. Run it with Python 3 and `doctor` from the target project's directory, or pass `--project <path>` before the action. Its output includes the engine checkout, editor and broker commands.

- Use the native `termin_agent_editor` MCP tools when configured for this project and targeting a user-opened editor. Start with `get_editor_state` and verify `project_path` before edits. For an explicitly requested project setup, run the launcher with `setup-mcp`; open a fresh session (Codex or Qwen) in that project to load the configuration. Qwen asks the user to approve the new project-level MCP server.
- In the current session, use the same launcher with `editor <command>` for a strictly scoped call. Examples include `editor editor-state`, `editor list-viewports` and `editor screenshot --path <path>`. If several sessions match, identify the requested editor using `editor sessions`, then use `editor --instance <id> <command>`.
- Launch agent-owned editors using the resolved `.terminproj` and SDK editor. Set `TERMIN_EDITOR_MCP=1`, `TERMIN_EDITOR_MCP_PORT=0`, and `TERMIN_EDITOR_MCP_SESSION_FILE` to a new file in a private temporary directory. Wait for the session descriptor. Use `editor --session <file> <command>` to target that instance while retaining the project check. Stop only the process you launched. For offscreen launch flags and examples, read `editor/termin-app/docs/editor-mcp.md` in the engine checkout.

## Run and verify Play

1. Read `get_editor_state` and check the active scene. Use `set_game_mode` with `enabled: true`, then poll state until `play_ready` is true. In CLI the corresponding commands are `editor-state` and `set-game-mode on`.
2. Take `editor_instance_id` and the runtime viewport's ID from a fresh `list_viewports`. Use `select_display` when the screenshot needs a specific Display.
3. Send input through `viewport_input` using the instance and viewport IDs from that listing. Use normalized viewport coordinates or, when clicking a point from a screenshot, use `space: screenshot` with its `capture_id` and pixel coordinates. Refresh the listing and screenshot after layout changes. Check `dispatched`, `handled` and the observed game state. Send mouse or key releases for any presses.
4. Capture the requested viewport or editor image, and include the observed outcome. Stop Play in an agent-owned test instance with `set_game_mode` and `enabled: false`.

Use `inspect_framegraph` and the framegraph capture tools for render passes and resources. Use the live schemas for arguments. For Python inspection or edits outside the typed tools, use `execute_python_script` in the selected, trusted editor. Prefer `scene_edit` for undo-aware transform edits, and read back scene state or capture the viewport after changes. See the same editor MCP guide for the Python namespace, framegraph captures and input schema.

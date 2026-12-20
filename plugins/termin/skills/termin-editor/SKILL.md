---
name: termin-editor
description: Connect to Termin Editor MCP, inspect a live scene, run a Play smoke test, send viewport input, capture an editor screenshot or diagnose the live editor framegraph.
---

# Work with the Termin Editor

Use this workflow for a live editor or unsaved edits. For a screenshot of a saved game scene with its own camera and HUD, use `termin preview <scene> --play --frames 60 -o game.png`. The `termin-player-capture` skill covers controlled steps, widget crops, HDR stages and visual comparisons with the editor closed.

## Select the project and session

Resolve `../../scripts/termin_agent.py` relative to this skill's directory. Run it with Python 3 and `doctor` from the target project's directory, or pass `--project <path>` before the action. Its output includes the engine checkout, editor and broker commands.

- Use the native `termin_agent_editor` MCP tools when configured for this project and targeting a user-opened editor. Start with `get_editor_state` and verify `project_path` before edits. For an explicitly requested project setup, run the launcher with `setup-mcp`; open a fresh session (Codex or Qwen) in that project to load the configuration. Qwen asks the user to approve the new project-level MCP server.
- In the current session, use the same launcher with `editor <command>` for a strictly scoped call. Examples include `editor editor-state`, `editor list-viewports` and `editor screenshot --path <path>`. If several sessions match, identify the requested editor using `editor sessions`, then use `editor --instance <id> <command>`.
- Launch agent-owned editors using the resolved `.terminproj` and SDK editor. Set `TERMIN_EDITOR_MCP=1`, `TERMIN_EDITOR_MCP_PORT=0`, and `TERMIN_EDITOR_MCP_SESSION_FILE` to a new file in a private temporary directory. Wait for the session descriptor. Use `editor --session <file> <command>` to target that instance while retaining the project check. Stop only the process you launched. See `editor_guide` from doctor for the complete protocol.

On Linux with Vulkan, append `--headless --offscreen-backend vulkan --offscreen-size 1600x1000 --frames 1000000` to keep an offscreen editor available for MCP. The default headless run ends after **one frame**. In a disposable session in Edit mode, open a generated project scene with `exec 'scene_file_controller.load_scene_from_file("/absolute/project/Scenes/Demo.scene")'`. Verify `active_scene.identity` with `editor-state`. Changing scenes replaces the open graph. Preserve unsaved user work.

## Bake lighting in an open project

Use **Scene → Bake Lighting…** or `execute_python_script` with `print(lighting_bake.start(quality="preview", spacing=0.5, bounces=2))`. Use 0 for sky visibility alone or 1–4 for directional diffuse light from sky, emissive PBR surfaces and Mixed/Baked lights. **Bake Mode** on `LightComponent` selects Dynamic (live), Mixed (reflections baked) or Baked (diffuse direct light and reflections baked). Save intended edits first. Poll in separate calls with `print(lighting_bake.running, lighting_bake.message, lighting_bake.result)`. A loop inside the editor blocks completion. Use `lighting_bake.start(check=True)` to compare the saved scene with its bake. Read `changed_entities` and `changed_lights` in `lighting_bake.result`. Edits and checks leave the current lighting attached. The scene authoring skill covers static mesh flags, `termin bake-lighting --probe … --normal …` and three runnable demos.

For shadows on fixed surfaces set **Lightmap (texels/m)** or call `lighting_bake.start(check=True, lightmap_density=16)`. Inspect `lighting_bake.result["lightmap"]` for the estimated size, then run `lighting_bake.start(lightmap_density=16)` to bake. The atlas and movable-object probes share one file. Omitted density inherits the saved setting. Set `lightmap_density=0` to keep only probes. Use `termin bake-lighting <scene> --check --lightmap-probe <UUID> <section> <triangle> <u> <v>` to inspect a mapped surface.

After a successful bake or check, `lighting_bake.result["lightmap"]["sampling"]` reports recovered centers, guarded footprints and center-only texels. Inspect `recoveries` for example locations on thin trim by entity UUID, triangle, world position and atlas pixel. A stale report with `lightmap sampling changed` calls for a normal bake with the existing settings.

## Run and verify Play

1. Read `get_editor_state` and check the active scene. Use `set_game_mode` with `enabled: true`, then poll state until `play_ready` is true. In CLI the corresponding commands are `editor-state` and `set-game-mode on`.
2. Take `editor_instance_id` and the runtime viewport's ID from a fresh `list_viewports`. For a screenshot from the game camera, use `select_display` with the **display** ID where `kind` is `runtime`. In the CLI, run `select-display <editor_instance_id> <display_id>`. Allow a frame before `screenshot --path <path>`.
3. Send input through `viewport_input` using the instance and viewport IDs from that listing. Use normalized viewport coordinates or, when clicking a point from a screenshot, use `space: screenshot` with its `capture_id` and pixel coordinates. Refresh the listing and screenshot after layout changes. Check `dispatched`, `handled` and the observed game state. Send mouse or key releases for any presses.
4. Capture the requested viewport or editor image, and include the observed outcome. Stop Play in an agent-owned test instance with `set_game_mode` and `enabled: false`. Close your disposable editor with `exec 'request_editor_close()'`.

Use `inspect_framegraph` and the framegraph capture tools for render passes and resources. Use the live schemas for arguments. For Python inspection or edits outside the typed tools, use `execute_python_script` in the selected, trusted editor. Prefer `scene_edit` for undo-aware transform edits, and read back scene state or capture the viewport after changes. See the same editor MCP guide for the Python namespace, framegraph captures and input schema.

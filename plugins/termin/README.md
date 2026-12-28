# Termin Agent Plugin

The local Termin plugin uses the SDK and stdio broker from a Termin engine checkout.

| Skill | When to use it |
| --- | --- |
| [Termin Scene Authoring](skills/termin-scene-authoring/SKILL.md) | Generate scenes and prefabs, bake lighting, validate and preview geometry. |
| [Termin Player Capture](skills/termin-player-capture/SKILL.md) | Capture saved gameplay, HUD widgets, camera series and HDR render stages. Compare screenshots. |
| [Termin Editor](skills/termin-editor/SKILL.md) | Inspect a live editor, unsaved edits, Play mode and the editor framegraph. |

## Install in Codex CLI

From the engine checkout, with a built SDK and Python 3.10 or newer available as `python`:

```sh
codex plugin marketplace add ./plugins
codex plugin add termin@termin-local
```

Open a fresh Codex session in the Termin project. Codex caches the plugin. After updating the checkout, rerun `codex plugin add termin@termin-local` and start a fresh session to load changed skills. Check the installed version with `codex plugin list --marketplace termin-local`.

The installed skills resolve the launcher relative to their own files. To run it manually from a game project:

```sh
python /path/to/termin/plugins/termin/scripts/termin_agent.py doctor
```

Open `docs_index` for the handbook contents or append a query such as `global_position` to the `docs_search_command` argument list. Run it from the game directory. Results give a path relative to `engine_root` and a line number in that checkout.

The launcher finds the nearest directory with a single `.terminproj` and looks for the engine in its ancestors or a sibling checkout named `termin`. It also recognizes the launcher's own checkout and an engine with `sdk/bin/termin` on PATH. For other layouts, pass `--project` and `--engine-root` before or after the action. With `editor`, place launcher options before the broker command. `TERMIN_AGENT_ENGINE` supplies an engine default for the launcher. Run `task build` in the engine checkout if the SDK is missing.

## Capture gameplay without opening the editor

Use the `termin` executable reported by `doctor` from the game directory.
On Linux, prefix the first command with `xvfb-run -a` for a virtual display.

```sh
termin preview Scenes/Main.scene --play --frames 60 -o game.png
termin image-diff reference.png game.png -o diff.png
```

`doctor` reports `player_guide` for controlled simulation, `capture_guide` for choosing the right capture method and `capture_example` for two runnable series. Run `termin_python -I <capture_example>` from `engine_root` for the demo. Adapt its project path, scene and camera poses for your game.

## Build and check a first scene

From a game project, run the launcher against a new or empty trial directory.
The [bridge example](skills/termin-scene-authoring/scripts/generate_bridge.py)
creates a prefab and three instances, validates the level and renders two PNGs
in `views/`. Add `--no-preview` on a machine without a rendering device.

```sh
python3 /path/to/termin/plugins/termin/scripts/termin_agent.py example /tmp/termin-bridge
termin inspect /tmp/termin-bridge/Bridge.scene --search Deck
termin inspect --component LightComponent --search shadow
termin inspect --assets material
```

Use the absolute paths from `doctor` if SDK tools are outside PATH. Its
`scene_guide`, `scene_example` and `editor_guide` point to the full reference,
the generator and the editor protocol. The
[scene skill](skills/termin-scene-authoring/SKILL.md) includes a short script
for a new level and instructions for editing existing scenes. For repeatable
project outputs, use `GenerationSession` with a stable generator name.
It checks the whole batch against the local hashes in
`.termin/generated/registry.json` before replacing any files.

## Bake lighting

`doctor` reports a `lighting_guide` and a runnable `lighting_example`.
Run the [canopy generator](skills/termin-scene-authoring/scripts/generate_lighting.py)
in a scratch project using `termin_python <lighting_example> Probe.terminproj`.
The generated scene has a hidden roof and two movable spheres.

```sh
termin bake-lighting Scenes/Probe.scene --spacing 0.5
termin bake-lighting Scenes/Probe.scene --check --probe -3 0 1 --probe 3 0 1
```

The first point should see less sky than the second. For other scenes, mark
fixed opaque geometry with `MeshRenderer.bake_static` and save before baking.
For colored light from emissive panels and diffuse sky reflections use
`termin_python <indirect_example> Probe.terminproj` and run
`termin bake-lighting Scenes/Gallery.scene --bounces 2 --spacing 0.25 --probe -3.9 0.2 1.48 --probe 3.9 0.2 1.48`.
The first probe should be warm and the second blue. Check `indirect_rgb`
in the JSON. Baking new surface data needs Vulkan and Slang.

For a furnished room with mixed sunlight, a baked point light and a movable
white sphere, use `termin_python <room_example> Probe.terminproj`. The optional
`--no-sun` and `--no-lamp` flags produce separate scenes for comparison.
Use `--detail` for `RoomDetail.scene` with a local probe grid and selective
lightmap density. Try `--spacing 1 --bounces 2 --lightmap-density 8` and
`termin preview Scenes/RoomDetail.scene --debug lighting.probe_volumes -o bounds.png`.

```sh
termin bake-lighting Scenes/Room.scene --bounces 2 --spacing 0.25
termin bake-lighting Scenes/Room.scene --check --probe 0.24 -0.40 0.65 --normal -1 0 0 --normal 1 0 0
```

Check `representation` for `sh1` and compare `probes[0].directions[].diffuse_rgb`.
For each light, `bake_mode="dynamic"` is the real-time default, `"mixed"`
bakes only reflections and `"baked"` includes diffuse direct light too.
See the [lighting guide](../../docs/render/bake-lighting.md) for the JSON
report, editor workflow and supported materials.

For detailed shadows on static surfaces keep the sphere on directional probes
and add a [lightmap](../../docs/render/lightmaps.md) to the same file.
Use `--check --lightmap-density 16` first to estimate the atlas size without writing.

```sh
termin bake-lighting Scenes/Room.scene --lightmap-density 16
termin bake-lighting Scenes/Room.scene --check --lightmap-probe Floor 0 2 0.25 0.40
```

The second command reads the actual texture under a point on the floor.
See `lightmap_probes[0].diffuse_rgb`. The editor uses the same setting in
**Scene → Bake Lighting…** and `lighting_bake.start(lightmap_density=16)`.
Inspect `lightmap.sampling.recoveries` for locations where the baker found
exposed surface beside a covered texel center. A check reporting
`lightmap sampling changed` means the old atlas needs a normal bake.
The existing layout can be reused.

## Connect the editor

Enable the local MCP server in the editor settings or start it with `TERMIN_EDITOR_MCP=1`. From the project directory:

```sh
python /path/to/termin/plugins/termin/scripts/termin_agent.py setup-mcp
```

This registers `termin_agent_editor` in the project's `.codex/config.toml` and `.qwen/settings.json`, using absolute paths and strict project selection. The project needs to be trusted by Codex, and a fresh Qwen session asks the user to approve the new project-level MCP server. Start a fresh session in the project to load the entry. Restarting the editor keeps the broker configuration usable.

The editor broker is registered per project because the portable plugin's bundled MCP working directory is inside the installed plugin. For immediate calls, including from the session that sets up MCP, use the launcher with `editor editor-state` or `editor list-viewports`. Add `--session <file>` or `--instance <id>` after `editor` to select an instance belonging to the same project.

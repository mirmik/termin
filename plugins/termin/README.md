# Termin Agent Plugin

The local Termin plugin provides two skills for Termin projects. **Termin Scene Authoring** covers SDK Python, prefabs, validation and headless preview. **Termin Editor** covers project-bound editor operations, Play tests and framegraph captures. It uses the SDK and stdio broker from a Termin engine checkout.

## Install in Codex CLI

From the engine checkout, with a built SDK and Python 3.10 or newer available as `python`:

```sh
codex plugin marketplace add ./plugins
codex plugin add termin@termin-local
```

Open a fresh Codex session in the Termin project. The installed skills resolve the launcher relative to their own files. To run it manually from a game project:

```sh
python /path/to/termin/plugins/termin/scripts/termin_agent.py doctor
```

The launcher finds the nearest directory with a single `.terminproj` and looks for the engine in its ancestors or a sibling checkout named `termin`. For other layouts, pass `--project` and `--engine-root` before or after the action. With `editor`, place launcher options before the broker command. `TERMIN_AGENT_ENGINE` supplies an engine default for the launcher. Run `task build` in the engine checkout if the SDK is missing.

## Connect the editor

Enable the local MCP server in the editor settings or start it with `TERMIN_EDITOR_MCP=1`. From the project directory:

```sh
python /path/to/termin/plugins/termin/scripts/termin_agent.py setup-mcp
```

This registers `termin_agent_editor` in the project's `.codex/config.toml` and `.qwen/settings.json`, using absolute paths and strict project selection. The project needs to be trusted by Codex, and a fresh Qwen session asks the user to approve the new project-level MCP server. Start a fresh session in the project to load the entry. Restarting the editor keeps the broker configuration usable.

The editor broker is registered per project because the portable plugin's bundled MCP working directory is inside the installed plugin. For immediate calls, including from the session that sets up MCP, use the launcher with `editor editor-state` or `editor list-viewports`. Add `--session <file>` or `--instance <id>` after `editor` to select an instance belonging to the same project.

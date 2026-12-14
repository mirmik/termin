"""
Command-line entry point for Termin Player.

Usage:
    python -m termin.player path/to/project --scene main.scene
    python -m termin.player path/to/project --scene main.scene --headless
"""

import argparse
import math
import sys
from pathlib import Path

from termin.player.monitor_preference import (
    is_monitor_index,
    monitor_preference_path,
    read_monitor_preference,
    write_monitor_preference,
)


def _resolve_monitor(selector: str, names: list[str]) -> int:
    if is_monitor_index(selector):
        index = int(selector)
        if index < len(names):
            return index
    else:
        matches = [i for i, name in enumerate(names) if name == selector]
        if len(matches) == 1:
            return matches[0]
        if matches:
            raise ValueError(f"Ambiguous monitor {selector!r}; use an index from --list-monitors")
    raise ValueError(f"Unknown monitor {selector!r}; see --list-monitors")


def _manage_monitor_preference(args) -> None:
    path = monitor_preference_path()
    if args.set_monitor is not None:
        name = args.set_monitor
        if is_monitor_index(name):
            from termin.window import list_monitors

            names = [monitor.name for monitor in list_monitors()]
            name = names[_resolve_monitor(name, names)]
            if names.count(name) != 1:
                raise ValueError(
                    f"Multiple monitors named {name!r}. Use --monitor {args.set_monitor} for this run"
                )
        write_monitor_preference(path, name)
        print(f"Saved play monitor: {name}")
    elif args.clear_monitor:
        path.unlink(missing_ok=True)
        print("Play monitor: automatic")
    else:
        selector = read_monitor_preference(path)
        print(f"Saved play monitor: {selector}" if selector is not None else "Play monitor: automatic")


def main():
    parser = argparse.ArgumentParser(
        description="Run a Termin project in standalone player mode"
    )
    parser.add_argument(
        "project",
        type=str,
        nargs="?",
        help="Path to project directory",
    )
    parser.add_argument(
        "--scene", "-s",
        type=str,
        default=None,
        help="Scene file to load (default: first .scene file found)",
    )
    parser.add_argument(
        "--width", "-W",
        type=int,
        default=None,
        help="Window width override (default: project/build setting)",
    )
    parser.add_argument(
        "--height", "-H",
        type=int,
        default=None,
        help="Window height override (default: project/build setting)",
    )
    parser.add_argument(
        "--title", "-t",
        type=str,
        default="Termin Player",
        help="Window title",
    )
    window_mode = parser.add_mutually_exclusive_group()
    monitor_commands = parser.add_mutually_exclusive_group()
    monitor_commands.add_argument(
        "--list-monitors", action="store_true", help="List monitor indices, names and bounds and exit"
    )
    monitor_commands.add_argument("--set-monitor", metavar="INDEX|NAME", help="Save a monitor by name (index requires a connected display)")
    monitor_commands.add_argument("--show-monitor", action="store_true", help="Show the saved monitor")
    monitor_commands.add_argument("--clear-monitor", action="store_true", help="Restore automatic monitor selection")
    parser.add_argument("--monitor", metavar="INDEX|NAME", help="Request a monitor from --list-monitors")
    parser.add_argument("--use-saved-monitor", action="store_true", help=argparse.SUPPRESS)
    window_mode.add_argument(
        "--fullscreen",
        action="store_const",
        const=True,
        default=None,
        dest="fullscreen",
        help="Start in fullscreen desktop mode, overriding project/build settings",
    )
    window_mode.add_argument(
        "--windowed",
        action="store_const",
        const=False,
        default=None,
        dest="fullscreen",
        help="Start in a normal window, overriding project/build settings",
    )
    parser.add_argument(
        "--headless",
        action="store_true",
        help="Run project scene update loop without window, RenderingManager, or rendering",
    )
    parser.add_argument(
        "--frames",
        type=int,
        default=None,
        help="Number of frames to run in --headless mode (default: run until quit/interrupted)",
    )
    parser.add_argument(
        "--dt",
        type=float,
        default=1.0 / 60.0,
        help="Simulation dt per frame in --headless mode (default: 1/60)",
    )
    parser.add_argument(
        "--no-assets",
        action="store_true",
        help="Skip source asset scanning in --headless mode",
    )
    parser.add_argument(
        "--no-modules",
        action="store_true",
        help="Skip project module loading in --headless mode",
    )
    parser.add_argument(
        "--no-stdlib-sync",
        action="store_true",
        help="Skip synchronizing SDK stdlib resources into the source project",
    )
    parser.add_argument(
        "--mcp",
        action="store_true",
        help="Enable player MCP diagnostics (requires a window)",
    )
    parser.add_argument(
        "--mcp-host",
        type=str,
        default=None,
        help="Player MCP bind host (default: 127.0.0.1)",
    )
    parser.add_argument(
        "--mcp-port",
        type=int,
        default=None,
        help="Player MCP bind port (default: 8766)",
    )
    parser.add_argument(
        "--mcp-token",
        type=str,
        default=None,
        help="Player MCP bearer token (default: generated)",
    )
    parser.add_argument(
        "--mcp-session-file",
        type=str,
        default=None,
        help="Player MCP session file path (default: /tmp/termin-player-mcp.json)",
    )

    args = parser.parse_args()
    if args.set_monitor is not None or args.show_monitor or args.clear_monitor:
        try:
            _manage_monitor_preference(args)
        except (OSError, RuntimeError, ValueError) as error:
            parser.error(f"Cannot manage saved play monitor: {error}")
        return
    if args.monitor is not None and args.headless:
        parser.error("--monitor requires a window")
    selector = args.monitor
    if args.use_saved_monitor and selector is None and not args.headless and not args.list_monitors:
        try:
            selector = read_monitor_preference(monitor_preference_path())
        except (OSError, ValueError) as error:
            print(f"Warning: Cannot read saved play monitor: {error}", file=sys.stderr)

    monitor_index = None
    if args.list_monitors or selector is not None:
        from termin.window import list_monitors

        try:
            monitors = list_monitors()
            if args.list_monitors:
                for i, monitor in enumerate(monitors):
                    print(f"{i}\t{monitor.name}\t{monitor.width}x{monitor.height} at ({monitor.x}, {monitor.y})")
                return
            monitor_index = _resolve_monitor(selector, [monitor.name for monitor in monitors])
        except (RuntimeError, ValueError) as error:
            if args.list_monitors or args.monitor is not None:
                parser.error(str(error))
            print(f"Warning: {error}. Using automatic monitor selection.", file=sys.stderr)
    mcp_options = _mcp_options_from_args(args)
    if args.headless and (args.mcp or mcp_options):
        parser.error("Player MCP options require a window and cannot be used with --headless")

    if args.frames is not None and args.frames < 0:
        parser.error("--frames must be non-negative")
    if not math.isfinite(args.dt) or args.dt < 0.0:
        parser.error("--dt must be finite and non-negative")

    if args.project is None:
        parser.error("project is required")

    project_path = Path(args.project)
    if not project_path.exists():
        print(f"Error: Project path does not exist: {project_path}")
        sys.exit(1)

    if not args.no_stdlib_sync:
        try:
            _sync_project_stdlib(project_path)
        except OSError as exc:
            print(
                f"Error: Failed to synchronize Termin stdlib into {project_path}: {exc}",
                file=sys.stderr,
            )
            sys.exit(1)

    # Find scene file
    scene_name = args.scene
    if scene_name is None:
        # Look for first .scene file (recursively)
        scene_files = list(project_path.rglob("*.scene"))
        if not scene_files:
            print(f"Error: No .scene files found in {project_path}")
            sys.exit(1)
        # Use relative path from project root
        scene_name = str(scene_files[0].relative_to(project_path))
        print(f"Using scene: {scene_name}")

    if args.headless:
        from termin.player import run_headless_project

        stats = run_headless_project(
            project_path=project_path,
            scene_name=scene_name,
            frames=args.frames,
            dt=args.dt,
            load_assets=not args.no_assets,
            load_modules=not args.no_modules,
        )
        if stats.exit_code != 0:
            sys.exit(stats.exit_code)
        return

    from termin.player import run_project

    exit_code = run_project(
        project_path=project_path,
        scene_name=scene_name,
        width=args.width,
        height=args.height,
        title=args.title,
        fullscreen=args.fullscreen,
        monitor_index=monitor_index,
        mcp_enabled=args.mcp,
        mcp_options=mcp_options,
    )
    if exit_code:
        sys.exit(exit_code)


def _sync_project_stdlib(project_path: Path) -> None:
    from termin.stdlib import sync_stdlib

    result = sync_stdlib(project_path)
    if result.copied > 0:
        print(f"Synchronized Termin stdlib: {result.copied} file(s) updated")


def _mcp_options_from_args(args) -> dict[str, object]:
    options: dict[str, object] = {}
    if args.mcp_host is not None:
        options["host"] = args.mcp_host
    if args.mcp_port is not None:
        options["port"] = args.mcp_port
    if args.mcp_token is not None:
        options["token"] = args.mcp_token
    if args.mcp_session_file is not None:
        options["session_file"] = args.mcp_session_file
    return options


if __name__ == "__main__":
    main()

"""
Command-line entry point for Termin Player.

Usage:
    python -m termin.player path/to/project --scene main.scene
    python -m termin.player path/to/project --scene main.scene --headless
"""

import argparse
import sys
from pathlib import Path


def _resolve_monitor(selector: str, names: list[str]) -> int:
    if selector.isascii() and selector.isdecimal():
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
    parser.add_argument("--list-monitors", action="store_true", help="List monitor indices, names and bounds and exit")
    parser.add_argument("--monitor", metavar="INDEX|NAME", help="Request a monitor from --list-monitors")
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
        help="Enable the player MCP diagnostics endpoint",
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
    if args.monitor is not None and args.headless:
        parser.error("--monitor requires a window")
    monitor_index = None
    if args.list_monitors or args.monitor is not None:
        from termin.window import list_monitors

        try:
            monitors = list_monitors()
            if args.list_monitors:
                for i, monitor in enumerate(monitors):
                    print(f"{i}\t{monitor.name}\t{monitor.width}x{monitor.height} at ({monitor.x}, {monitor.y})")
                return
            monitor_index = _resolve_monitor(args.monitor, [monitor.name for monitor in monitors])
        except (RuntimeError, ValueError) as error:
            parser.error(str(error))
    mcp_options = _mcp_options_from_args(args)

    if args.frames is not None and args.frames < 0:
        parser.error("--frames must be non-negative")
    if args.dt < 0.0:
        parser.error("--dt must be non-negative")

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

    run_project(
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

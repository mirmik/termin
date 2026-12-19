"""One startup policy for source projects and packaged desktop games."""

import argparse
import json
import os
import sys
from pathlib import Path
from tempfile import NamedTemporaryFile


def monitor_preference_path() -> Path:
    if os.name == "nt":
        root = os.environ.get("APPDATA") or Path.home() / "AppData" / "Roaming"
    else:
        root = os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config"
    return Path(root) / "termin" / "play-monitor.json"


def game_monitor_path(application_id: str) -> Path:
    from termin.project.application_identity import ProjectApplicationIdentity

    # Validate the identifier before using a bundle field in a local path.
    identity = ProjectApplicationIdentity.from_dict({"id": application_id}, project_name="")
    return monitor_preference_path().parent / "games" / identity.application_id / "monitor.json"


def is_monitor_index(selector: str) -> bool:
    return selector.isascii() and selector.isdecimal()


def read_monitor_preference(path: Path) -> str | None:
    try:
        selector = json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        return None
    if not isinstance(selector, str) or not selector.strip():
        raise ValueError("expected a non-empty monitor name")
    if is_monitor_index(selector):
        raise ValueError(
            f"Legacy monitor index {selector} may have changed. "
            "Check --list-monitors and run --set-monitor again"
        )
    return selector


def write_monitor_preference(path: Path, selector: str) -> None:
    if not selector.strip():
        raise ValueError("expected a non-empty monitor name")
    if is_monitor_index(selector):
        raise ValueError("A numeric display name cannot be saved reliably. Use --monitor for this run")
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent, delete=False)
    temp_path = Path(temp.name)
    try:
        with temp:
            json.dump(selector, temp, ensure_ascii=False)
            temp.write("\n")
        temp_path.replace(path)
    finally:
        temp_path.unlink(missing_ok=True)


def save_monitor(path: Path, selector: str | int | None) -> None:
    """Persist selectors for the next launch. Resolve indices to stable names now."""
    if selector is None:
        path.unlink(missing_ok=True)
        return
    if isinstance(selector, int):
        if selector < 0:
            raise ValueError("Monitor index must be non-negative")
        selector = str(selector)
    if is_monitor_index(selector):
        from termin.window import list_monitors, resolve_monitor

        monitors = list_monitors()
        index = resolve_monitor(selector, monitors)
        name = monitors[index].name
        if sum(m.name == name for m in monitors) != 1:
            raise ValueError(f"Multiple monitors named {name!r}. Use --monitor {selector} for this run")
        if name in {"auto", "primary", "cursor"} or name.startswith("name:") or is_monitor_index(name):
            name = "name:" + name
        selector = name
    if selector == "name:":
        raise ValueError("expected a non-empty monitor name")
    write_monitor_preference(path, selector)


def select_monitor(explicit: str | None, game_path: Path, *, use_play_default: bool) -> int | None:
    """An explicit auto is a choice, not a missing value."""
    if explicit is not None:
        from termin.window import resolve_monitor

        return resolve_monitor(explicit)
    paths = [game_path]
    if use_play_default:
        paths.append(monitor_preference_path())
    for path in paths:
        try:
            selector = read_monitor_preference(path)
            if selector is not None:
                from termin.window import resolve_monitor

                return resolve_monitor(selector)
        except (OSError, RuntimeError, ValueError) as error:
            print(f"Warning: {path}: {error}. Ignoring saved monitor.", file=sys.stderr, flush=True)
    return None


def add_monitor_arguments(parser: argparse.ArgumentParser) -> None:
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--list-monitors", action="store_true", help="List connected monitors and exit")
    choices = "auto|primary|cursor|INDEX|NAME"
    group.add_argument("--monitor", metavar=choices, help="Override the monitor for this launch")
    group.add_argument("--set-monitor", metavar=choices, help="Remember a monitor for future launches")
    group.add_argument("--show-monitor", action="store_true", help="Show the saved monitor")
    group.add_argument("--clear-monitor", action="store_true", help="Clear the saved monitor")


def manage_monitor(args: argparse.Namespace, game_path: Path | None) -> bool:
    if args.list_monitors:
        from termin.window import list_monitors

        for i, monitor in enumerate(list_monitors()):
            print(f"{i}\t{monitor.name}\t{monitor.width}x{monitor.height} at ({monitor.x}, {monitor.y})", flush=True)
        return True
    if args.set_monitor is None and not args.clear_monitor and not args.show_monitor:
        return False
    path = game_path if game_path is not None else monitor_preference_path()
    label = "game" if game_path is not None else "play"
    if not args.show_monitor:
        save_monitor(path, args.set_monitor)
    saved = read_monitor_preference(path)
    print(f"Saved {label} monitor: {saved}" if saved is not None else f"{label.title()} monitor: automatic",
          flush=True)
    return True


def prepare_packaged_monitor(application_id: str, project_name: str) -> tuple[int | None, int | None, str]:
    """Return optional early exit code, requested SDL index and game identity to the host."""
    from termin.project.application_identity import default_project_application_identity

    # Existing version 2 manifests only carry project_name.
    if not application_id:
        application_id = default_project_application_identity(project_name).application_id
    parser = argparse.ArgumentParser(add_help=False, allow_abbrev=False, exit_on_error=False)
    add_monitor_arguments(parser)
    try:
        args, _ = parser.parse_known_args()
        path = game_monitor_path(application_id)
        if manage_monitor(args, path):
            return 0, None, application_id
        return None, select_monitor(args.monitor, path, use_play_default=False), application_id
    except (argparse.ArgumentError, OSError, RuntimeError, ValueError) as error:
        print(f"termin_player: {error}", file=sys.stderr, flush=True)
        return 2, None, application_id

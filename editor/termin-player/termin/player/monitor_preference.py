"""Workstation-local display preference for `termin play`."""

import json
import os
from pathlib import Path
from tempfile import NamedTemporaryFile


def monitor_preference_path() -> Path:
    if os.name == "nt":
        root = os.environ.get("APPDATA") or Path.home() / "AppData" / "Roaming"
    else:
        root = os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config"
    return Path(root) / "termin" / "play-monitor.json"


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

"""Install the complete checkout SDK in /opt/termin on Linux."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys


DESKTOP_ENTRY = """[Desktop Entry]
Name=Termin
Comment=3D Engine and Editor
Exec=/opt/termin/bin/termin_launcher %F
Terminal=false
Type=Application
Categories=Development;Graphics;3DGraphics;
Keywords=3d;editor;engine;cad;
"""


def _check_destination(root: Path) -> tuple[Path, dict[Path, Path], Path]:
    """Recognize the previous launcher link, even when its SDK was removed."""
    prefix = root / "opt/termin"
    if prefix.is_symlink() or (prefix.exists() and not prefix.is_dir()):
        raise RuntimeError(f"refusing to modify an unexpected installation path: {prefix}")
    if prefix.is_dir() and any(prefix.iterdir()) and not (prefix / "bin/termin_launcher").is_file():
        raise RuntimeError(f"refusing to modify a non-SDK directory: {prefix}")

    links = {root / "usr/local/bin" / name: prefix / "bin" / name for name in ("termin", "termin_editor")}
    for link, target in links.items():
        allowed = {target}
        if link.name == "termin":
            allowed.add(prefix / "bin/termin_launcher")
        if link.is_symlink():
            if Path(os.readlink(link)) in allowed:
                continue
        elif not link.exists():
            continue
        raise RuntimeError(f"refusing to replace an unrelated command: {link}")
    desktop = root / "usr/share/applications/termin.desktop"
    if desktop.is_symlink() or (
        desktop.exists() and (not desktop.is_file() or desktop.read_bytes() != DESKTOP_ENTRY.encode())
    ):
        raise RuntimeError(f"refusing to replace an unrelated desktop entry: {desktop}")
    return prefix, links, desktop


def install(sdk: Path, root: Path) -> None:
    for name in ("termin", "termin_launcher", "termin_editor", "termin_python"):
        program = sdk / "bin" / name
        if not program.is_file() or not os.access(program, os.X_OK):
            raise RuntimeError(f"missing executable {program}. Run 'task build' first.")
    prefix, links, desktop = _check_destination(root)
    if sdk.resolve() == prefix.resolve():
        raise RuntimeError(f"refusing to copy the SDK onto itself: {prefix}")
    print(f"Installing SDK from {sdk} to {prefix}", flush=True)
    prefix.mkdir(parents=True, exist_ok=True)
    subprocess.run(["rsync", "-a", "--delete", f"{sdk}/", f"{prefix}/"], check=True)
    for link, target in links.items():
        link.parent.mkdir(parents=True, exist_ok=True)
        link.unlink(missing_ok=True)
        link.symlink_to(target)
    desktop.parent.mkdir(parents=True, exist_ok=True)
    desktop.write_text(DESKTOP_ENTRY, encoding="utf-8")


def uninstall(root: Path) -> None:
    prefix, links, desktop = _check_destination(root)
    print(f"Removing SDK from {prefix}", flush=True)
    for link in links:
        link.unlink(missing_ok=True)
    desktop.unlink(missing_ok=True)
    if prefix.is_dir():
        shutil.rmtree(prefix)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="task install:sdk --",
        description="Mirror sdk/ to /opt/termin, replacing its previous contents. Requires root.",
        allow_abbrev=False,
    )
    parser.add_argument(
        "--remove",
        "--uninstall",
        "-r",
        action="store_true",
        help="Remove /opt/termin, its commands and its desktop entry",
    )
    args = parser.parse_args(argv)
    if os.geteuid() != 0:
        parser.error("installing or removing the system SDK requires root")
    try:
        if args.remove:
            uninstall(Path("/"))
        else:
            install(Path(__file__).resolve().parents[2] / "sdk", Path("/"))
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print("Done.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

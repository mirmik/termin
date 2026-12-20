"""Install the SDK in /opt/termin or register the checkout's launcher on Linux."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ICON = Path("share/icons/hicolor/256x256/apps/termin-editor-icon.png")
SYSTEM_SDK = Path("/opt/termin")
MODULE_INSTALL_MARKER = ".termin-module-sdk-installing"

_ENTRY = """[Desktop Entry]
Name=Termin
Comment=3D Engine and Editor
Exec={launcher} %F
Terminal=false
Type=Application
Categories={categories}
Keywords=3d;editor;engine;cad;
"""
_LEGACY_ENTRY = _ENTRY.format(launcher="/opt/termin/bin/termin_launcher", categories="Development;Graphics;3DGraphics;")


def desktop_entry(sdk: Path) -> str:
    # Exec has its own quoting rules, applied after desktop string unescaping.
    launcher = str(sdk / "bin/termin_launcher")
    if sdk != SYSTEM_SDK:
        if any(c in launcher for c in "\n\r\t"):
            raise ValueError(f"unsupported desktop launcher path: {launcher!r}")
        quoted = "".join("\\" + c if c in '\\"$`' else c for c in launcher)
        launcher = '"' + quoted.replace("\\", "\\\\").replace("%", "%%") + '"'
    icon = str(sdk / ICON).replace("\\", "\\\\")
    entry = _ENTRY.format(launcher=launcher, categories="Graphics;3DGraphics;")
    return entry + f"Icon={icon}\nStartupWMClass=termin\n"


def _check_desktop(desktop: Path, entries: tuple[str, ...]) -> None:
    if desktop.is_symlink() or (
        desktop.exists() and (not desktop.is_file() or desktop.read_bytes() not in [e.encode() for e in entries])
    ):
        raise RuntimeError(f"refusing to replace an unrelated desktop entry: {desktop}")


def _check_launcher(sdk: Path) -> None:
    launcher = sdk / "bin/termin_launcher"
    if not launcher.is_file() or not os.access(launcher, os.X_OK):
        raise RuntimeError(f"missing executable {launcher}. Run 'task build' first.")
    if not (sdk / ICON).is_file():
        raise RuntimeError(f"missing application icon {sdk / ICON}. Run 'task build' first.")


def user_desktop(sdk: Path, *, remove: bool) -> None:
    """Keep the per-user entry tied to this checkout, without copying the SDK."""
    data_home = Path(os.environ.get("XDG_DATA_HOME", ""))
    if not data_home.is_absolute():
        data_home = Path.home() / ".local/share"
    desktop = data_home / "applications/termin.desktop"
    entry = desktop_entry(sdk)
    _check_desktop(desktop, (entry,))
    if remove:
        desktop.unlink(missing_ok=True)
        print(f"Removed {desktop}")
    else:
        _check_launcher(sdk)
        desktop.parent.mkdir(parents=True, exist_ok=True)
        desktop.write_text(entry, encoding="utf-8")
        print(f"Registered {sdk} in {desktop}")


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
    _check_desktop(desktop, (desktop_entry(SYSTEM_SDK), _LEGACY_ENTRY))
    return prefix, links, desktop


def _module_sdk_id(sdk: Path) -> bytes | None:
    if (sdk / MODULE_INSTALL_MARKER).exists():
        raise RuntimeError(f"SDK installation in progress or incomplete: {sdk}. Finish 'task build' first.")
    header = sdk / "include/termin_modules/sdk_header_id.h"
    return header.read_bytes() if header.is_file() else None


def _copy_sdk(sdk: Path, destination: Path, sdk_id: bytes | None) -> None:
    destination.mkdir(parents=True, exist_ok=True)
    marker = destination / MODULE_INSTALL_MARKER
    marker.touch()
    subprocess.run(
        ["rsync", "-a", "--delete", "--exclude", f"/{MODULE_INSTALL_MARKER}", f"{sdk}/", f"{destination}/"],
        check=True,
    )
    if _module_sdk_id(sdk) != sdk_id:
        raise RuntimeError(f"SDK headers changed during installation: {sdk}. Retry the installation.")
    marker.unlink()


def install(sdk: Path, root: Path) -> None:
    sdk_id = _module_sdk_id(sdk)
    _check_launcher(sdk)
    for name in ("termin", "termin_editor", "termin_python"):
        program = sdk / "bin" / name
        if not program.is_file() or not os.access(program, os.X_OK):
            raise RuntimeError(f"missing executable {program}. Run 'task build' first.")
    prefix, links, desktop = _check_destination(root)
    if sdk.resolve() == prefix.resolve():
        raise RuntimeError(f"refusing to copy the SDK onto itself: {prefix}")
    print(f"Installing SDK from {sdk} to {prefix}", flush=True)
    if (prefix / "bin/termin_launcher").is_file():
        _copy_sdk(sdk, prefix, sdk_id)
    else:
        # A partial first copy without a launcher would be indistinguishable
        # from a foreign directory on retry. Publish only the validated tree.
        prefix.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=prefix.parent, prefix=".termin-install-") as work:
            staged = Path(work) / "sdk"
            _copy_sdk(sdk, staged, sdk_id)
            staged.rename(prefix)
    for link, target in links.items():
        link.parent.mkdir(parents=True, exist_ok=True)
        link.unlink(missing_ok=True)
        link.symlink_to(target)
    desktop.parent.mkdir(parents=True, exist_ok=True)
    desktop.write_text(desktop_entry(SYSTEM_SDK), encoding="utf-8")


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
        description="Mirror sdk/ to /opt/termin as root, or register the local SDK in the desktop menu.",
        allow_abbrev=False,
    )
    parser.add_argument(
        "--user-desktop",
        action="store_true",
        help="Only manage this user's desktop entry pointing to the checkout SDK. No root required.",
    )
    parser.add_argument(
        "--remove",
        "--uninstall",
        "-r",
        action="store_true",
        help="Remove the selected installation or, with --user-desktop, just the user's entry",
    )
    args = parser.parse_args(argv)
    if not args.user_desktop and os.geteuid() != 0:
        parser.error("installing or removing the system SDK requires root")
    sdk = Path(__file__).resolve().parents[2] / "sdk"
    try:
        if args.user_desktop:
            user_desktop(sdk, remove=args.remove)
        elif args.remove:
            uninstall(Path("/"))
        else:
            install(sdk, Path("/"))
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print("Done.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

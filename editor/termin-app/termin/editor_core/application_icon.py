"""Shared application-icon setup for Termin's SDL windows."""

from __future__ import annotations

from collections.abc import Iterator
from contextlib import contextmanager
import os
from pathlib import Path
import sys

from termin.base import log


_ICON_PATH = Path(__file__).resolve().parents[1] / "resources" / "icons" / "termin-editor-icon.bmp"
_DESKTOP_ID = "termin"  # Must match the basename of termin.desktop.


@contextmanager
def editor_window_identity() -> Iterator[None]:
    """Set SDL2's app_id and WM_CLASS while it initializes the video driver.

    Wayland compositors can look up the icon by app_id even without the
    toplevel-icon protocol. Don't pass our identity on to games we launch.
    """
    added = []
    try:
        if sys.platform == "linux":
            for key in ("SDL_VIDEO_WAYLAND_WMCLASS", "SDL_VIDEO_X11_WMCLASS"):
                if key not in os.environ:
                    os.environ[key] = _DESKTOP_ID
                    added.append(key)
        yield
    finally:
        for key in added:
            del os.environ[key]


def editor_icon_path() -> Path:
    """Return the packaged BMP used by SDL for editor-family windows."""

    return _ICON_PATH


def apply_editor_window_icon(window) -> bool:
    """Apply the packaged editor icon, logging a visible error on failure."""

    path = editor_icon_path()
    if not path.is_file():
        log.error(f"[application_icon] packaged editor icon is missing: {path}")
        return False

    try:
        window.set_icon_bmp(str(path))
    except RuntimeError as error:
        log.error(f"[application_icon] failed to apply editor icon: {error}")
        return False
    return True

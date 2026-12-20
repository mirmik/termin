import os
from pathlib import Path
import struct
import sys

import pytest

from termin.editor_core.application_icon import apply_editor_window_icon, editor_icon_path, editor_window_identity


class _RecordingWindow:
    def __init__(self) -> None:
        self.icon_path: str | None = None

    def set_icon_bmp(self, path: str) -> None:
        self.icon_path = path


def test_editor_icon_is_packaged_and_applied() -> None:
    window = _RecordingWindow()

    assert apply_editor_window_icon(window)
    assert window.icon_path == str(editor_icon_path())
    assert Path(window.icon_path).is_file()
    assert Path(window.icon_path).suffix == ".bmp"


def test_icon_exports_preserve_transparency() -> None:
    path = editor_icon_path()
    bmp = path.read_bytes()
    assert struct.unpack_from("<H", bmp, 28) == (32,)
    offset, = struct.unpack_from("<I", bmp, 10)
    alpha = bmp[offset + 3::4]
    assert alpha[0] == 0 and max(alpha) == 255

    png = path.with_suffix(".png").read_bytes()
    assert png[24:26] == bytes((8, 6))  # 8-bit RGBA in the PNG header
    ico = path.with_suffix(".ico").read_bytes()
    reserved, kind, count = struct.unpack_from("<HHH", ico)
    assert (reserved, kind) == (0, 1)
    frames = {}
    for index in range(count):
        width, height, _, _, _, depth, length, offset = struct.unpack_from("<BBBBHHII", ico, 6 + index * 16)
        assert width == height and depth == 32
        frame = ico[offset:offset + length]
        assert frame[24:26] == bytes((8, 6))
        frames[width or 256] = frame
    assert {16, 32, 48, 256} <= frames.keys()
    assert frames[256] == png


@pytest.mark.skipif(sys.platform != "linux", reason="SDL2 desktop identity on Linux")
def test_sdl_identity_is_scoped_to_video_startup(monkeypatch):
    wayland = "SDL_VIDEO_WAYLAND_WMCLASS"
    x11 = "SDL_VIDEO_X11_WMCLASS"
    monkeypatch.delenv(wayland, raising=False)
    monkeypatch.delenv(x11, raising=False)
    with editor_window_identity():
        assert os.environ[wayland] == os.environ[x11] == "termin"
    assert wayland not in os.environ and x11 not in os.environ

    monkeypatch.setenv(x11, "explicit")
    with pytest.raises(RuntimeError, match="video"):
        with editor_window_identity():
            assert os.environ[x11] == "explicit"
            raise RuntimeError("video")
    assert os.environ[x11] == "explicit"
    assert wayland not in os.environ

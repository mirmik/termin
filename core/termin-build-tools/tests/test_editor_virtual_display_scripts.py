from __future__ import annotations

import runpy
import struct
from types import SimpleNamespace
import zlib
from pathlib import Path

import pytest


REPOSITORY_ROOT = Path(__file__).resolve().parents[3]
WRAPPER = REPOSITORY_ROOT / "scripts" / "termin-editor-virtual-display"
WRAPPER_GLOBALS = runpy.run_path(str(WRAPPER))
SMOKE_GLOBALS = runpy.run_path(str(REPOSITORY_ROOT / "scripts" / "smoke-editor-virtual-display"))
VirtualDisplayError = WRAPPER_GLOBALS["VirtualDisplayError"]
_editor_environment = WRAPPER_GLOBALS["_editor_environment"]
_validate_glxinfo = WRAPPER_GLOBALS["_validate_glxinfo"]
_png_has_visible_pixel = SMOKE_GLOBALS["_png_has_visible_pixel"]
_run_outer = WRAPPER_GLOBALS["_run_outer"]

MANAGED_LAUNCHERS = (
    "smoke-python-module-hot-reload",
    "smoke-cpp-module-cascade-hot-reload",
    "smoke-sdk-editor-shaders",
    "smoke-editor-mcp-offscreen",
    "smoke-editor-virtual-display",
    "termin-editor-virtual-display",
)


def _glxinfo(*, vendor: str = "Mesa", renderer: str = "llvmpipe") -> str:
    return "\n".join(
        (
            f"OpenGL vendor string: {vendor}",
            f"OpenGL renderer string: {renderer}",
            "OpenGL core profile version string: 4.6 (Core Profile) Mesa 26.0.3",
            "OpenGL core profile shading language version string: 4.60",
        )
    )


def test_glx_preflight_accepts_supported_mesa_llvmpipe() -> None:
    capabilities = _validate_glxinfo(_glxinfo())

    assert capabilities["vendor"] == "Mesa"
    assert capabilities["renderer"] == "llvmpipe"
    assert capabilities["glsl"] == "4.60"


@pytest.mark.parametrize(
    ("vendor", "renderer", "message"),
    (
        ("NVIDIA Corporation", "NVIDIA GeForce", "requires Mesa"),
        ("Mesa", "AMD Radeon", "requires Mesa llvmpipe"),
    ),
)
def test_glx_preflight_rejects_non_baseline_renderer(
    vendor: str,
    renderer: str,
    message: str,
) -> None:
    with pytest.raises(VirtualDisplayError, match=message):
        _validate_glxinfo(_glxinfo(vendor=vendor, renderer=renderer))


def test_editor_environment_forces_isolated_mcp_and_software_opengl(
    tmp_path: Path,
) -> None:
    environment = _editor_environment(
        {
            "PATH": "/usr/bin",
            "TERMIN_BACKEND": "vulkan",
            "WAYLAND_DISPLAY": "wayland-7",
            "WAYLAND_SOCKET": "11",
            "SDL_VIDEODRIVER": "wayland",
            "SDL_VIDEO_DRIVER": "wayland",
            "XDG_SESSION_TYPE": "wayland",
            "DISPLAY": ":118",
            "XAUTHORITY": "/tmp/xvfb-run.test/Xauthority",
        },
        sdk_root=tmp_path / "sdk",
        session_file=tmp_path / "session.json",
        gl_version="4.6",
        glsl_version="460",
    )

    assert environment["DISPLAY"] == ":118"
    assert environment["XAUTHORITY"] == "/tmp/xvfb-run.test/Xauthority"
    assert environment["SDL_VIDEODRIVER"] == "x11"
    assert environment["SDL_VIDEO_DRIVER"] == "x11"
    assert environment["XDG_SESSION_TYPE"] == "x11"
    assert "WAYLAND_DISPLAY" not in environment
    assert "WAYLAND_SOCKET" not in environment
    assert environment["TERMIN_BACKEND"] == "opengl"
    assert environment["LIBGL_ALWAYS_SOFTWARE"] == "1"
    assert environment["MESA_GL_VERSION_OVERRIDE"] == "4.6"
    assert environment["MESA_GLSL_VERSION_OVERRIDE"] == "460"
    assert environment["TERMIN_EDITOR_MCP"] == "1"
    assert environment["TERMIN_EDITOR_MCP_PORT"] == "0"
    assert environment["TERMIN_EDITOR_MCP_SESSION_FILE"] == str(tmp_path / "session.json")


@pytest.mark.parametrize("script_name", MANAGED_LAUNCHERS)
def test_linux_smoke_launcher_uses_shared_process_ownership(script_name: str) -> None:
    source = (REPOSITORY_ROOT / "scripts" / script_name).read_text(encoding="utf-8")

    assert "termin_build.managed_process import" in source
    assert "start_new_session" not in source
    assert "os.killpg" not in source
    assert ".terminate()" not in source
    assert ".kill()" not in source


def test_virtual_display_wrapper_closes_managed_xvfb_group(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    events: list[object] = []

    class FakeProcess:
        returncode = 0

        def wait(self) -> int:
            events.append("wait")
            return self.returncode

    class FakeManaged:
        process = FakeProcess()

        @classmethod
        def start(cls, command: list[str], **options: object) -> FakeManaged:
            events.append((command, options))
            return cls()

        def close(self) -> None:
            events.append("close")

    monkeypatch.setitem(_run_outer.__globals__, "ManagedProcess", FakeManaged)
    monkeypatch.setitem(
        _run_outer.__globals__,
        "_require_program",
        lambda name, *, purpose: Path("/usr/bin") / name,
    )

    result = _run_outer(
        args=SimpleNamespace(
            screen="640x360x24",
            mesa_gl_version="4.6",
            mesa_glsl_version="460",
            editor_args=[],
        ),
        editor=tmp_path / "termin_editor",
        project=tmp_path / "Project.terminproj",
        environment={"TERMIN_EDITOR_MCP_SESSION_FILE": str(tmp_path / "session.json")},
        runtime_dir=tmp_path,
        shader_compiler=tmp_path / "termin_shaderc",
    )

    assert result == 0
    command, options = events[0]
    assert command[0] == str(Path("/usr/bin") / "xvfb-run")
    assert "-noreset" in command[command.index("-s") + 1].split()
    assert options["env"]["TERMIN_VIRTUAL_DISPLAY_INTERNAL"] == "1"
    assert events[-2:] == ["wait", "close"]


@pytest.mark.parametrize("script_name", ("smoke-python-module-hot-reload", "smoke-cpp-module-cascade-hot-reload"))
@pytest.mark.parametrize("code", (0, 1))
def test_reload_smoke_reports_exit_before_mcp(tmp_path: Path, script_name: str, code: int) -> None:
    script = runpy.run_path(str(REPOSITORY_ROOT / "scripts" / script_name))
    process = SimpleNamespace(poll=lambda: code)
    with pytest.raises(script["SmokeError"], match=f"exited with code {code} before MCP"):
        script["_wait_for_mcp"](process, tmp_path / "helper", tmp_path / "session.json", {}, 0.1)


def _write_rgb_png(path: Path, pixel: tuple[int, int, int]) -> None:
    raw = b"\x00" + bytes(pixel)
    chunks = []
    for chunk_type, payload in (
        (b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0)),
        (b"IDAT", zlib.compress(raw)),
        (b"IEND", b""),
    ):
        chunks.append(
            struct.pack(">I", len(payload)) + chunk_type + payload + struct.pack(">I", zlib.crc32(chunk_type + payload))
        )
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + b"".join(chunks))


def test_virtual_display_smoke_detects_visible_png_pixel(tmp_path: Path) -> None:
    black = tmp_path / "black.png"
    visible = tmp_path / "visible.png"
    _write_rgb_png(black, (0, 0, 0))
    _write_rgb_png(visible, (0, 1, 0))

    assert not _png_has_visible_pixel(black)
    assert _png_has_visible_pixel(visible)

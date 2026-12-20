"""Preview saved source scenes with the desktop SDK."""

from __future__ import annotations

import json
import math
import subprocess
from collections.abc import Mapping, Sequence
from dataclasses import dataclass, field
from pathlib import Path
from tempfile import TemporaryDirectory

from termin.launcher.recent import resolve_project_path
from termin.project.scene_paths import project_scene_identity
from termin.shader_tools import resolve_sdk_tool


_VIEWS = ("perspective", "top", "front", "side")


class ScenePreviewError(RuntimeError):
    """The preview worker could not load, render, or release a scene."""


@dataclass(frozen=True)
class PreviewCamera:
    """Camera in world coordinates with a vertical field of view in degrees."""

    eye: tuple[float, float, float]
    target: tuple[float, float, float]
    up: tuple[float, float, float] = (0.0, 0.0, 1.0)
    projection: str = "perspective"
    fov_y: float = 45.0
    ortho_size: float = 5.0
    near_clip: float = 0.05
    far_clip: float = 1000.0

    def _parameters(self) -> dict:
        eye = _coordinates(self.eye, "eye")
        target = _coordinates(self.target, "target")
        up = _coordinates(self.up, "up")
        if eye == target or math.hypot(*up) == 0:
            raise ValueError("eye and target must differ and up must be nonzero")
        if self.projection not in ("perspective", "orthographic"):
            raise ValueError("projection must be perspective or orthographic")
        fov_y, ortho_size, near_clip, far_clip = (
            float(value) for value in (self.fov_y, self.ortho_size, self.near_clip, self.far_clip)
        )
        if not math.isfinite(fov_y) or not 0 < fov_y < 180:
            raise ValueError("fov_y must be between 0 and 180 degrees")
        if not math.isfinite(ortho_size) or ortho_size <= 0:
            raise ValueError("ortho_size must be positive and finite")
        if not math.isfinite(far_clip) or not 0 < near_clip < far_clip:
            raise ValueError("clip planes must satisfy 0 < near_clip < far_clip")
        return {
            "eye": eye,
            "target": target,
            "up": up,
            "projection": self.projection,
            "fov_y": fov_y,
            "ortho_size": ortho_size,
            "near_clip": near_clip,
            "far_clip": far_clip,
        }


@dataclass(frozen=True)
class PreviewFrame:
    """One PNG, with a precise camera or an automatically framed view preset."""

    output: str | Path
    camera: PreviewCamera | str = "perspective"
    size: tuple[int, int] = (1280, 720)
    debug_geometry: Mapping[str, bool] = field(default_factory=dict)

    def _parameters(self) -> dict:
        output = _png_path(self.output)
        return {"output": str(output), **_view_parameters(self.camera, self.size, self.debug_geometry)}


@dataclass(frozen=True)
class DebugGeometryLayer:
    """One debug geometry type registered by the project or the engine."""

    stable_id: str
    display_name: str
    category: str
    default_enabled: bool


def render_frames(
    project: str | Path, scene: str | Path, frames: Sequence[PreviewFrame],
) -> tuple[Path, ...]:
    """Render a sequence of frames from one scene load in an isolated SDK process."""
    requests = [frame._parameters() for frame in frames]
    if not requests:
        raise ValueError("at least one preview frame is required")
    outputs = tuple(Path(request["output"]) for request in requests)
    if len(outputs) != len(set(outputs)):
        raise ValueError("each preview frame must have a distinct output path")
    _run_preview(project, scene, requests)
    return outputs


def show_preview(
    project: str | Path,
    scene: str | Path,
    *,
    camera: PreviewCamera | str = "perspective",
    size: tuple[int, int] = (1280, 720),
    debug_geometry: Mapping[str, bool] | None = None,
) -> None:
    """Show a source scene in a native window and wait for it to close."""
    view = _view_parameters(camera, size, debug_geometry)
    _run_preview(project, scene, [], window=view)


def list_debug_geometry(project: str | Path, scene: str | Path) -> tuple[DebugGeometryLayer, ...]:
    """Discover the debug geometry IDs available for a source scene."""
    result = _run_preview(project, scene, [])
    return tuple(DebugGeometryLayer(**item) for item in result["debug_geometry"])


def _coordinates(values, name: str) -> tuple[float, float, float]:
    coordinates = tuple(float(value) for value in values)
    if len(coordinates) != 3 or not all(math.isfinite(value) for value in coordinates):
        raise ValueError(f"{name} must contain three finite coordinates")
    return coordinates


def _view_parameters(
    camera: PreviewCamera | str,
    size: tuple[int, int],
    debug_geometry: Mapping[str, bool] | None,
) -> dict:
    if isinstance(camera, PreviewCamera):
        camera = camera._parameters()
    elif camera not in _VIEWS:
        raise ValueError(f"unknown preview view: {camera!r}")
    size = tuple(size)
    if len(size) != 2 or any(type(value) is not int or value <= 0 for value in size):
        raise ValueError("size must contain two positive integers")
    debug = dict(debug_geometry) if debug_geometry is not None else {}
    if any(not isinstance(key, str) or type(value) is not bool for key, value in debug.items()):
        raise ValueError("debug_geometry must map stable IDs to booleans")
    return {"camera": camera, "size": size, "debug_geometry": debug}


def _png_path(path: str | Path) -> Path:
    output = Path(path).expanduser().resolve()
    if output.suffix.lower() != ".png":
        raise ValueError(f"preview output must be a .png file: {output}")
    return output


def _render_play(
    project: str | Path, scene: Path, destination: Path, size: tuple[int, int],
    *, frames: int, dt: float, timeout: float,
) -> Path:
    if frames < 0:
        raise ValueError("--frames must be non-negative")
    for name, value in (("--dt", dt), ("--timeout", timeout)):
        if not math.isfinite(value) or value < 0:
            raise ValueError(f"{name} must be finite and non-negative")
    output = _png_path(destination)
    output.parent.mkdir(parents=True, exist_ok=True)
    # Publish only when the isolated Player has also shut down successfully.
    with TemporaryDirectory(prefix=".termin-play-", dir=output.parent) as directory:
        staged = Path(directory) / "frame.png"
        _run_preview(project, scene, [], play={
            "output": str(staged), "size": size, "count": frames, "dt": dt, "timeout": timeout,
        })
        staged.replace(output)
    return output


def _run_preview(
    project: str | Path, scene: str | Path, frames: list[dict], *, window: dict | None = None,
    play: dict | None = None,
) -> dict:
    project_file = resolve_project_path(str(Path(project).expanduser()))
    if project_file is None:
        raise ValueError(f"could not select a .terminproj file in {project}")
    project_root = Path(project_file).parent.resolve()
    requested_path = Path(scene).expanduser()
    scene_path = (project_root / requested_path).resolve()
    if play is None and requested_path.is_absolute() and not scene_path.is_relative_to(project_root):
        if scene_path.suffix != ".scene":
            raise ValueError(f"scene path must have a .scene suffix: {scene_path}")
        identity = scene_path.as_posix()
    else:
        identity = project_scene_identity(project_root, scene_path)
    if not scene_path.is_file():
        raise FileNotFoundError(f"scene does not exist: {scene_path}")
    python = resolve_sdk_tool("termin_python", Path(__file__))
    if python is None:
        raise ScenePreviewError("could not find the desktop SDK termin_python")

    with TemporaryDirectory(prefix="termin-scene-preview-") as directory:
        workspace = Path(directory)
        request = workspace / "request.json"
        request.write_text(
            json.dumps({"project": str(project_root), "scene": identity, "frames": frames,
                        "window": window, "play": play}),
            encoding="utf-8",
        )
        completed = subprocess.run(
            [str(python), "-I", "-B", "-m", "termin.scene_preview._worker", str(request)],
            stdout=2,  # Send worker diagnostics to the parent's stderr.
            check=False,
        )
        response = workspace / "response.json"
        if not response.is_file():
            raise ScenePreviewError(f"preview worker returned no result (exit {completed.returncode})")
        result = json.loads(response.read_text(encoding="utf-8"))
        if completed.returncode != 0:
            raise ScenePreviewError(result.get("error", f"preview worker exited with {completed.returncode}"))
        return result


__all__ = ["DebugGeometryLayer", "PreviewCamera", "PreviewFrame", "ScenePreviewError",
           "list_debug_geometry", "render_frames", "show_preview"]

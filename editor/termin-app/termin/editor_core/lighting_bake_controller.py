"""Bake a saved scene in a separate SDK process and publish on the UI thread."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
import json
import logging
import math
from pathlib import Path
import subprocess
from tempfile import TemporaryFile
import time
from typing import BinaryIO

from termin.player.bake_lighting import apply_baked_lighting, lighting_path
from termin.render import scene_render_state
from termin.shader_tools import resolve_sdk_tool

from .signal import Signal


_logger = logging.getLogger(__name__)


@dataclass(frozen=True)
class BakeTarget:
    scene: object
    path: Path

    def matches(self, other: BakeTarget | None) -> bool:
        return other is not None and self.scene is other.scene and self.path == other.path

    def artifact_stamp(self) -> tuple | None:
        try:
            info = lighting_path(self.path).stat()
        except FileNotFoundError:
            return None
        return info.st_ino, info.st_size, info.st_mtime_ns


@dataclass
class _Job:
    target: BakeTarget
    process: subprocess.Popen
    output: BinaryIO
    deadline: float
    check: bool


class LightingBakeController:
    """Run explicit lighting jobs and attach changes to the selected scene's artifact."""

    def __init__(
        self,
        project_file: str | Path | None,
        target: Callable[[], BakeTarget | None],
        request_render: Callable[[], None],
    ) -> None:
        self.project_file = Path(project_file).resolve() if project_file else None
        self.target = target
        self.request_render = request_render
        self.changed = Signal()
        self.message = ""
        self.result: dict | None = None
        self._job: _Job | None = None
        self._observed: BakeTarget | None = None
        self._stamp: tuple | None = None

    @property
    def running(self) -> bool:
        return self._job is not None

    @property
    def active_representation(self) -> str | None:
        """Report what the current authoring scene actually samples."""
        target = self.target()
        if target is None:
            return None
        state = scene_render_state(target.scene)
        if state.has_directional_lighting:
            return "sh1"
        if state.has_indirect_lighting:
            return "rgb"
        return "sky" if state.has_sky_visibility else None

    @property
    def active_lightmaps(self) -> bool:
        target = self.target()
        return target is not None and scene_render_state(target.scene).has_lightmaps

    @property
    def next_deadline(self) -> float | None:
        return self._job.deadline if self._job is not None else None

    def _notify(self, message: str) -> None:
        self.message = message
        self.changed.emit(message)
        self.request_render()

    def scene_changed(self) -> None:
        """Track document switches and Save As. Scene loading owns initial attachment."""
        target = self.target()
        previous = self._observed
        if previous is not None and previous.matches(target):
            return
        self._observed = target
        self._stamp = None
        if not self.running:
            self.result = None
            self.message = ""
        if target is None:
            return
        try:
            self._stamp = target.artifact_stamp()
            if previous is not None and previous.scene is target.scene:
                # Save As keeps the scene alive but selects a different sidecar.
                applied = apply_baked_lighting(target.scene, target.path)
                if self._stamp is not None and not applied:
                    self._notify(f"Cannot load baked lighting for {target.path.name}. See the editor log.")
                else:
                    self.request_render()
        except Exception as error:
            _logger.exception("Could not read lighting for %s", target.path)
            self._notify(f"Cannot read lighting for {target.path.name}: {error}")

    def artifact_changed(self, path: str) -> None:
        """Receive a debounced file event, including bakes started by another process."""
        target = self.target()
        if target is None or lighting_path(target.path) != Path(path).resolve():
            return
        if self._job is not None and not self._job.check and self._job.target.matches(target):
            # Bake completion applies its output. Check never writes the file.
            return
        try:
            stamp = target.artifact_stamp()
            if target.matches(self._observed) and stamp == self._stamp:
                return
            self.result = None
            applied = apply_baked_lighting(target.scene, target.path)
            self._observed = target
            self._stamp = stamp
        except Exception as error:
            _logger.exception("Could not read lighting for %s", target.path)
            self._notify(f"Cannot read lighting for {target.path.name}: {error}")
            return
        if stamp is None:
            self._notify(f"Baked lighting removed for {target.path.name}.")
        elif applied:
            self._notify(f"Loaded updated lighting for {target.path.name}.")
        else:
            self._notify(f"Cannot load baked lighting for {target.path.name}. See the editor log.")

    def start(
        self, *, quality: str | None = None, spacing: float | None = None,
        bounces: int | None = None, lightmap_density: float | None = None,
        check: bool = False, force: bool = False,
    ) -> bool:
        """Start the SDK command. Omitted settings reuse the on-disk bake, like the CLI."""
        if self.running:
            return False
        target = self.target()
        self.result = None
        if self.project_file is None or target is None:
            self._notify("Open a project and save an authoring scene before baking.")
            return False
        if check and force:
            self._notify("Choose either Check or Rebuild.")
            return False
        if bounces is not None and (type(bounces) is not int or not 0 <= bounces <= 4):
            self._notify("Bounces must be an integer from 0 to 4.")
            return False
        if lightmap_density is not None:
            if (type(lightmap_density) not in (int, float)
                    or not math.isfinite(lightmap_density) or lightmap_density < 0):
                self._notify("Lightmap density must be a finite, non-negative number of texels per metre.")
                return False
            if lightmap_density > 0 and bounces == 0:
                self._notify("Lightmaps require 1–4 bounces. Set lightmap density to 0 for sky visibility only.")
                return False
        try:
            python = resolve_sdk_tool("termin_python", Path(__file__))
            if python is None:
                raise FileNotFoundError("Cannot find termin_python in the desktop SDK.")
            args = [
                str(python), "-I", "-B", "-m", "termin.player.bake_lighting", str(target.path),
                "--project", str(self.project_file),
            ]
            if quality is not None:
                args.extend(["--quality", quality])
            if spacing is not None:
                args.extend(["--spacing", str(spacing)])
            if bounces is not None:
                args.extend(["--bounces", str(bounces)])
            if lightmap_density is not None:
                args.extend(["--lightmap-density", str(lightmap_density)])
            if check:
                args.append("--check")
            elif force:
                args.append("--force")
            # A large project can produce more diagnostics than a pipe holds.
            # Drain the JSON only on exit. SDK logs inherit the editor's stderr.
            output = TemporaryFile()
            try:
                process = subprocess.Popen(args, stdin=subprocess.DEVNULL, stdout=output)
            except BaseException:
                output.close()
                raise
        except Exception as error:
            _logger.exception("Could not start lighting job for %s", target.path)
            self._notify(f"Cannot start lighting job: {error}")
            return False
        self._job = _Job(target, process, output, time.monotonic() + 0.1, check)
        verb = "Checking" if check else "Rebuilding" if force else "Baking"
        self._notify(f"{verb} lighting for {target.path.name}…")
        return True

    def poll(self) -> None:
        job = self._job
        if job is None:
            return
        now = time.monotonic()
        if now < job.deadline:
            return
        code = job.process.poll()
        if code is None:
            job.deadline = now + 0.1
            return
        self._job = None
        try:
            with job.output:
                job.output.seek(0)
                self._finish(job, json.load(job.output), code)
        except Exception as error:
            _logger.exception("Failed to process lighting result for %s", job.target.path)
            self._notify(f"Lighting job failed (exit {code}): {error}")

    def _finish(self, job: _Job, result: dict, code: int) -> None:
        target = job.target
        self.result = result
        status = result["status"]
        if code != 0 or not result["ok"]:
            issues = [item["message"] for item in result["diagnostics"]]
            summary = issues[0] if issues else "See the editor log."
            message = f"Lighting {status} for {target.path.name}: {summary}"
            if status not in {"missing", "stale"}:
                _logger.error("%s (exit %d)", message, code)
            self._notify(message)
            return
        if status not in {"current", "baked"} or Path(result["file"]).resolve() != target.path:
            raise ValueError("Unexpected lighting result or scene path")
        if not target.matches(self.target()):
            self._notify(f"Lighting {status} for {target.path.name}. The active scene changed.")
            return
        if not job.check:
            self._observed = target
            self._stamp = target.artifact_stamp()
            if not apply_baked_lighting(target.scene, target.path):
                self._notify(f"Cannot load baked lighting for {target.path.name}. See the editor log.")
                return
        self._notify(f"Lighting {status} for {target.path.name}.")

    def close(self) -> None:
        self._observed = None
        self._stamp = None
        job, self._job = self._job, None
        if job is not None:
            with job.output:
                if job.process.poll() is None:
                    job.process.terminate()
                    try:
                        job.process.wait(timeout=1)
                    except subprocess.TimeoutExpired:
                        _logger.warning("Lighting process did not terminate. Stopping it now.")
                        job.process.kill()
                        job.process.wait()

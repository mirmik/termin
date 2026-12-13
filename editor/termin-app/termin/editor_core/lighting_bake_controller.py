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

from termin.player.bake_lighting import apply_baked_lighting, baked_settings, lighting_path, static_layout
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

    def layout(self, *, include_materials: bool) -> tuple | None:
        try:
            return static_layout(self.scene, include_materials=include_materials)
        except (ValueError, RuntimeError, TypeError):
            # A temporary invalid mesh must still invalidate the live field.
            # The next edit (including Undo) retries the full comparison.
            _logger.exception("Could not read static geometry for %s", self.path)
            return None


@dataclass
class _Job:
    target: BakeTarget
    process: subprocess.Popen
    output: BinaryIO
    deadline: float


class LightingBakeController:
    """Own one job and debounce revalidation after edits to an authoring scene."""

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
        self.live_changes: dict = {}
        self._job: _Job | None = None
        self._observed: BakeTarget | None = None
        self._layout: tuple | None = None
        self._stamp: tuple | None = None
        self._include_materials = False
        self._recheck: float | None = None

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
        if self._job is None:
            return self._recheck
        if self._recheck is None:
            return self._job.deadline
        return min(self._job.deadline, self._recheck)

    def _notify(self, message: str) -> None:
        self.message = message
        self.changed.emit(message)
        self.request_render()

    def _track(self, target: BakeTarget | None, stamp: tuple | None, settings: dict | None = None) -> None:
        self._observed = target
        self._stamp = stamp
        self._recheck = None
        self._layout = None
        self._include_materials = False
        if target is None or stamp is None:
            return
        if settings is None:
            state = scene_render_state(target.scene)
            if state.has_sky_visibility:
                self._include_materials = state.has_indirect_lighting
            else:
                # Even a stale bake needs to be restored after Undo. Read its
                # mode once on load and keep it when the live field is cleared.
                settings = baked_settings(target.path)
        if settings:
            self._include_materials = settings.get("bounces", 0) > 0
        self._layout = target.layout(include_materials=self._include_materials)

    def resource_changed(self, kind: str) -> None:
        if self._stamp is None:
            return
        if kind in {"mesh", "glb"} or (self._include_materials and kind in {"material", "shader", "texture"}):
            self.scene_changed()

    def scene_changed(self, _history=None) -> None:
        """Track document switches, Save As, edits, Undo and Redo."""
        target = self.target()
        previous = self._observed
        if previous is not None and previous.matches(target):
            if self._stamp is not None:
                self._recheck = time.monotonic() + 0.3
            return
        self.live_changes = {}
        if not self.running:
            self.result = None
            self.message = ""
        if target is None:
            self._track(None, None)
            return
        try:
            if previous is not None and previous.scene is target.scene:
                # Save As can rekey a live scene without going through the loader.
                self._apply(target)
                self.request_render()
            self._track(target, target.artifact_stamp())
        except Exception as error:
            _logger.exception("Could not track lighting for %s", target.path)
            self._notify(f"Cannot track lighting for {target.path.name}: {error}")

    def _apply(self, target: BakeTarget) -> bool:
        self.live_changes = {}
        return apply_baked_lighting(target.scene, target.path, diagnostics=self.live_changes)

    def artifact_changed(self, path: str) -> None:
        """Receive a debounced file event, including bakes started by another process."""
        target = self.target()
        if target is None or lighting_path(target.path) != Path(path).resolve():
            return
        if self._job is not None and self._job.target.path == target.path:
            # The completion path checks the open scene before publishing.
            return
        stamp = target.artifact_stamp()
        if stamp == self._stamp:
            return
        self.result = None
        applied = self._apply(target)
        self._track(target, stamp)
        if stamp is None:
            self._notify(f"Baked lighting removed for {target.path.name}.")
        elif applied:
            self._notify(f"Loaded updated lighting for {target.path.name}.")
        else:
            self._notify(f"Updated lighting does not match {target.path.name}. Save and bake again.")

    def _refresh(self, target: BakeTarget) -> None:
        layout = target.layout(include_materials=self._include_materials)
        if layout is not None and self._layout == layout:
            return
        self._layout = layout
        self.result = None
        if self._apply(target):
            self._notify(f"Restored baked lighting for {target.path.name}.")
        else:
            if self.live_changes.get("changed_lights"):
                reason = "Mixed or baked lights changed."
            elif self.live_changes.get("sky_changed"):
                reason = "Sky lighting changed."
            elif any(item.get("reason") == "surface" for item in self.live_changes.get("changed_entities", ())):
                reason = "Static surfaces changed."
            else:
                reason = "Static geometry changed."
            self._notify(f"{reason} Save the scene and bake lighting again.")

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
        self._job = _Job(target, process, output, time.monotonic() + 0.1)
        verb = "Checking" if check else "Rebuilding" if force else "Baking"
        self._notify(f"{verb} lighting for {target.path.name}…")
        return True

    def poll(self) -> None:
        now = time.monotonic()
        job = self._job
        if job is not None and now >= job.deadline:
            code = job.process.poll()
            if code is None:
                job.deadline = now + 0.1
            else:
                self._job = None
                try:
                    with job.output:
                        job.output.seek(0)
                        self._finish(job.target, json.load(job.output), code)
                except Exception as error:
                    _logger.exception("Failed to process lighting result for %s", job.target.path)
                    self._notify(f"Lighting job failed (exit {code}): {error}")
        if self._recheck is not None and now >= self._recheck:
            self._recheck = None
            target = self.target()
            if target is not None and target.matches(self._observed):
                try:
                    self._refresh(target)
                except Exception as error:
                    _logger.exception("Failed to revalidate lighting for %s", target.path)
                    self._notify(f"Lighting check failed: {error}")

    def _finish(self, target: BakeTarget, result: dict, code: int) -> None:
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
        applied = self._apply(target)
        self._track(target, target.artifact_stamp(), result.get("settings"))
        if not applied:
            self._notify("Lighting differs from the open scene. Save your changes and bake again.")
            return
        self._notify(f"Lighting {status} for {target.path.name}.")

    def close(self) -> None:
        self._observed = None
        self._recheck = None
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

"""Bake, check and attach sky visibility and diffuse lighting for a saved scene."""

from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import sys

from termin.base import log
from termin.player._lighting_artifact import Lighting, lighting_path, settings_for
from termin.player._lighting_scene import Geometry, probe_grid, static_layout, trace_lighting
from termin.player._lighting_surfaces import rasterize
from termin.player.authoring_cli import reserve_json_output, resolve_authoring_project

__all__ = ["apply_baked_lighting", "bake_lighting", "baked_settings", "lighting_path", "static_layout"]


def baked_settings(scene_path: str | Path) -> dict | None:
    try:
        lighting = Lighting.read(lighting_path(scene_path))
        return lighting.settings if lighting else None
    except (OSError, ValueError) as error:
        log.error(f"[BakeLighting] Cannot read settings for {scene_path}: {error}")
        return None


def apply_baked_lighting(scene, scene_path: str | Path, *, diagnostics: dict | None = None) -> bool:
    """Attach only matching lighting. No sidecar means the ordinary scene ambience."""
    from termin.render import scene_render_state

    path = lighting_path(scene_path)
    state = scene_render_state(scene)
    try:
        lighting = Lighting.read(path)
        if lighting:
            if lighting.scene_uuid != scene.uuid:
                raise ValueError("the bake belongs to another scene")
            geometry = Geometry.collect(scene, keep_triangles=False, include_materials=lighting.sky is not None)
            changes = geometry.changes(lighting.objects)
            changes["sky_changed"] = geometry.sky != lighting.sky
            if diagnostics is not None:
                diagnostics.update(changes)
            if changes["changed_entities"] or changes["sky_changed"]:
                names = ", ".join(item["name"] for item in changes["changed_entities"][:4])
                log.warn(f"[BakeLighting] Stale lighting in {path}. Changed inputs: {names or 'sky'}")
            else:
                state.set_sky_visibility(
                    lighting.grid["origin"], lighting.grid["spacing"], lighting.values, lighting.indirect,
                )
                return True
    except (OSError, ValueError, RuntimeError, TypeError) as error:
        log.error(f"[BakeLighting] Cannot apply {path}: {error}")
    if state.has_sky_visibility:
        state.clear_sky_visibility()
    return False


def _source_digest(path: Path) -> bytes:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").digest()


@contextmanager
def _open_scene(project_file: Path, source: Path):
    from termin.engine import SceneKey, SceneRole
    from termin.player.project_authoring import open_authoring_project
    from termin_assets.data_asset import without_implicit_asset_metadata_writes

    with without_implicit_asset_metadata_writes(), open_authoring_project(project_file) as catalog:
        scene = catalog.scene_manager.load_scene(SceneKey(source.as_posix(), SceneRole.AUTHORING), str(source))
        if scene is None or not scene.uuid:
            raise ValueError(f"{source}: expected a saved scene with a stable UUID")
        yield scene


def _problem(report: dict, status: str, code: str, message: str) -> dict:
    report.update(ok=False, status=status)
    report["diagnostics"].append({"code": code, "message": message})
    if status == "error":
        log.error(f"[BakeLighting] {message}")
    return report


def _prepare(report, scene, settings, previous, *, check):
    geometry = Geometry.collect(scene, keep_triangles=not check, include_materials=settings["bounces"] > 0)
    report.update(
        scene_uuid=scene.uuid, settings=settings, bounds=geometry.bounds, static_meshes=len(geometry.objects),
        triangles=sum(obj["triangles"] for obj in geometry.objects.values()),
    )
    matching = previous is not None and previous.scene_uuid == scene.uuid
    if matching:
        report.update(geometry.changes(previous.objects))
        report["sky_changed"] = previous.sky is not None and geometry.sky is not None and previous.sky != geometry.sky
    if not geometry.objects:
        _problem(
            report, "stale" if matching and check else "error", "no_static_meshes",
            "No active static meshes. Set Bake Static Lighting on a visible entity's MeshRenderer or use "
            "SceneBuilder.mesh(..., bake_static=True), then save the scene.",
        )
        return None
    report["grid"] = probe_grid(geometry.bounds, settings["spacing"])
    reasons = []
    if previous is None:
        reasons.append("no saved lighting")
    elif not matching:
        reasons.append("different scene UUID")
    else:
        if report["changed_entities"]:
            reasons.append("static geometry or surfaces changed")
        if report["sky_changed"]:
            reasons.append("sky or ambient lighting changed")
        if settings != previous.settings:
            reasons.append("bake settings changed")
    if check and reasons:
        _problem(
            report, "missing" if previous is None else "stale", "lighting_outdated",
            "Run termin bake-lighting again (" + ", ".join(reasons) + ").",
        )
        return None
    return geometry, bool(reasons)


def bake_lighting(
    scene: str | Path, *, project: str | Path | None = None,
    quality: str | None = None, spacing: float | None = None, check: bool = False,
    bounces: int | None = None, force: bool = False, probes=(),
) -> dict:
    """Run in a dedicated SDK Python process. The result is the CLI's JSON report."""
    source = Path(scene).expanduser()
    report = {"file": str(source), "diagnostics": []}
    try:
        if check and force:
            raise ValueError("--check and --force are mutually exclusive")
        if project is None and source.is_file():
            source = source.resolve()
        project_file = resolve_authoring_project(Path(project) if project is not None else None, source)
        source = (project_file.parent / source).resolve()
        report["file"] = str(source)
        if source.suffix.lower() != ".scene" or not source.is_file():
            return _problem(report, "error", "invalid_scene", f"Expected an existing .scene file: {source}")
        path = lighting_path(source)
        report["artifact"] = str(path)
        try:
            previous = Lighting.read(path)
        except ValueError as error:
            if not force:
                return _problem(report, "error", "invalid_artifact", f"{error}. Use --force to replace it.")
            log.warn(f"[BakeLighting] Replacing invalid lighting data: {error}")
            previous = None
        before = _source_digest(source)
        with _open_scene(project_file, source) as live:
            uid = live.uuid
            defaults = previous.settings if previous and previous.scene_uuid == uid else {}
            settings = settings_for(
                quality if quality is not None else defaults.get("quality", "preview"),
                float(spacing if spacing is not None else defaults.get("spacing", 1.0)),
                bounces if bounces is not None else defaults.get("bounces", 0),
            )
            prepared = _prepare(report, live, settings, previous, check=check)
            if prepared is None:
                return report
            geometry, outdated = prepared
            surfaces = None
            if (outdated or force) and settings["bounces"]:
                surfaces = rasterize(project_file.parent, geometry.batches, settings["quality"], force=force, report=report)
            geometry.batches.clear()
        if outdated or force:
            values, rgb = trace_lighting(geometry, report["grid"], settings, surfaces)
            result = Lighting(uid, settings, geometry.objects, report["grid"], values, geometry.sky, rgb)
            status = "baked"
        else:
            result = previous
            status = "current"
        report["probes"] = [result.sample(point) for point in probes]
        if _source_digest(source) != before:
            return _problem(report, "error", "scene_changed", "Scene changed during the operation. Retry after saving.")
        if status == "baked":
            result.write(path)
        report.update(ok=True, status=status)
        return report
    except Exception as error:
        return _problem(report, "error", "bake_failed", f"{type(error).__name__}: {error}")


def _main() -> int:
    parser = argparse.ArgumentParser(
        prog="termin bake-lighting",
        description="Bake sky visibility and optional diffuse light from static PBR surfaces. Direct light stays dynamic. "
                    "Existing settings are reused unless overridden.",
        epilog="JSON on stdout, logs on stderr. Exit 0 for current or baked, 1 for missing or stale, 2 for errors.",
    )
    parser.add_argument("scene", type=Path, help="Project-relative or absolute .scene path")
    parser.add_argument("--project", type=Path, help=".terminproj file or project directory (default: discover)")
    parser.add_argument("--quality", choices=["preview", "final"], help="32 or 256 rays per probe (default: preview)")
    parser.add_argument("--spacing", type=float, help="Distance between probes in metres (default: 1)")
    parser.add_argument("--bounces", type=int, help="0 for sky visibility only (default), 1-4 for diffuse lighting")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--check", action="store_true", help="Check the inputs and existing result without writing")
    modes.add_argument("--force", action="store_true", help="Recompute even if the result is current or corrupt")
    parser.add_argument("--probe", action="append", type=float, nargs=3, metavar=("X", "Y", "Z"), dest="probes",
                        default=[], help="Report visibility and optional indirect RGB at a world position (repeatable)")
    args = parser.parse_args()
    with reserve_json_output() as output:
        report = bake_lighting(**vars(args))
        print(json.dumps(report, allow_nan=False), file=output)
    return 0 if report["ok"] else 1 if report["status"] in {"missing", "stale"} else 2


if __name__ == "__main__":
    sys.exit(_main())

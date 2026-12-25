"""Bake, check and attach sky visibility and diffuse lighting for a saved scene."""

from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import sys
from time import perf_counter

from termin.base import log
from termin.player._lighting_artifact import Lighting, settings_for
from termin.player._lighting_lights import light_counts
from termin.player._lighting_maps import prepare_layout
from termin.player._lighting_probes import collect_volumes, probe_atlas, probe_grid
from termin.player._lighting_scene import Geometry, trace_lighting
from termin.player._lighting_surfaces import rasterize
from termin.player.authoring_cli import read_scene_sources, reserve_json_output, resolve_authoring_project
from termin.project_modules.runtime_scene import apply_baked_lighting, lighting_path

__all__ = ["apply_baked_lighting", "bake_lighting", "baked_settings", "baked_summary", "lighting_path"]


def baked_summary(scene_path: str | Path) -> dict | None:
    try:
        lighting = Lighting.read(lighting_path(scene_path))
        return lighting.summary() if lighting else None
    except (OSError, ValueError) as error:
        log.error(f"[BakeLighting] Cannot read settings for {scene_path}: {error}")
        return None


def baked_settings(scene_path: str | Path) -> dict | None:
    summary = baked_summary(scene_path)
    return summary["settings"] if summary else None


def _changes(geometry: Geometry, lighting: Lighting) -> dict:
    changes = geometry.changes(lighting.objects)
    # Changing between sky-only and diffuse settings already explains why
    # a rebuild is due. There is no comparable light manifest on the sky side.
    diffuse = geometry.sky is not None and lighting.sky is not None
    changes["changed_lights"] = geometry.lights.changes(lighting.lights) if diffuse else []
    changes["sky_changed"] = geometry.sky is not None and lighting.sky is not None and geometry.sky != lighting.sky
    return changes


class _SceneChanged(Exception):
    pass


class _SceneInputs:
    """Hash the bytes passed to the parser, including each ancestor as it is discovered."""

    def __init__(self) -> None:
        self._digests: dict[Path, bytes] = {}

    def read_bytes(self, path: Path) -> bytes:
        data = path.read_bytes()
        self._digests[path] = hashlib.sha256(data).digest()
        return data

    def verify(self) -> None:
        for path, digest in self._digests.items():
            try:
                with path.open("rb") as stream:
                    current = hashlib.file_digest(stream, "sha256").digest()
            except OSError as error:
                raise _SceneChanged(f"Cannot recheck scene source {path}: {error}") from error
            if current != digest:
                raise _SceneChanged(f"Scene source changed during the operation: {path}. Retry after saving.")


@contextmanager
def _open_scene(project_file: Path, source: Path, inputs: _SceneInputs):
    from termin.engine import SceneKey, SceneRole
    from termin.player.project_authoring import open_authoring_project
    from termin.project_modules.scene_source import assemble_scene
    from termin_assets.data_asset import without_implicit_asset_metadata_writes

    documents = read_scene_sources(source, project_file.parent, read_bytes=inputs.read_bytes)
    if not documents[-1].uuid:
        raise ValueError(f"{source}: expected a saved scene with a stable UUID")
    with without_implicit_asset_metadata_writes(), open_authoring_project(project_file) as catalog:
        assembled = assemble_scene(documents, catalog.resource_manager.get_prefab_by_uuid)
        data = assembled.checked_data(log_prefix="[BakeLighting]")
        key = SceneKey(source.as_posix(), SceneRole.AUTHORING)
        scene = catalog.scene_manager.create_scene(key)
        if scene is None:
            raise RuntimeError(f"Could not create scene for {source}")
        scene.uuid = documents[-1].uuid
        scene.load_from_data(data, context=None, update_settings=True)
        catalog.scene_manager.set_scene_path(key, str(source))
        scene.notify_editor_start()
        yield scene, assembled.chain


def _problem(report: dict, status: str, code: str, message: str) -> dict:
    report.update(ok=False, status=status)
    report["diagnostics"].append({"code": code, "message": message})
    if status == "error":
        log.error(f"[BakeLighting] {message}")
    return report


def _prepare(report, scene, settings, previous, volumes, *, check, force):
    density = settings.get("lightmap_density", 0)
    geometry = Geometry.collect(scene, keep_triangles=not check, include_materials=settings["bounces"] > 0,
                                include_lightmaps=bool(density), estimate_layout=check and bool(density))
    report.update(
        scene_uuid=scene.uuid, settings=settings, bounds=geometry.bounds, static_meshes=len(geometry.objects),
        triangles=sum(obj["triangles"] for obj in geometry.objects.values()),
        lights=light_counts(geometry.lights.manifest), representation="sh1" if settings["bounces"] else "sky",
    )
    matching = previous is not None and previous.scene_uuid == scene.uuid
    if matching:
        report.update(_changes(geometry, previous))
        before = {p.volume.uuid: p.volume.metadata() for p in previous.volumes}
        after = {v.uuid: v.metadata() for v in volumes}
        if before or after:
            report["changed_volumes"] = [uid for uid in sorted(before.keys() | after.keys())
                                         if before.get(uid) != after.get(uid)]
    if not geometry.objects:
        _problem(
            report, "stale" if matching and check else "error", "no_static_meshes",
            "No active static meshes. Set Bake Static Lighting on a visible entity's MeshRenderer or use "
            "SceneBuilder.mesh(..., bake_static=True), then save the scene.",
        )
        return None
    reasons = []
    if previous is None:
        reasons.append("no saved lighting")
    elif not matching:
        reasons.append("different scene UUID")
    else:
        if report["changed_entities"]:
            reasons.append("static geometry or surfaces changed")
        if report["changed_lights"]:
            reasons.append("mixed or baked lights changed")
        if report["sky_changed"]:
            reasons.append("sky or ambient lighting changed")
        if report.get("changed_volumes"):
            reasons.append("local probe volumes changed")
        if settings != previous.settings:
            reasons.append("bake settings changed")
        if previous.sh is not None and previous.bsp is None:
            reasons.append("probe visibility needs baking")
        if density and previous.lightmap and previous.lightmap.needs_resampling:
            reasons.append("lightmap sampling changed")
    triangles = layout = None
    if not reasons and not force:
        # A matching saved RGB field remains usable until the next bake.
        report.update(previous.summary())
    else:
        report["grid"] = probe_grid(geometry.bounds, settings["spacing"], directional=settings["bounces"] > 0)
        if volumes:
            report["volumes"] = [v.metadata() for v in volumes]
        grids = [(report["grid"], 0)] + [(v.grid, 0) for v in volumes]
        report["probe_atlas"] = dict(probe_atlas(grids, report["representation"]), estimated_without_bsp=True)
        if not check or density:
            triangles = geometry.triangle_soup()
        if density:
            layout = prepare_layout(geometry.objects, triangles, density,
                                    previous if matching and not force else None, report)
    if check and reasons:
        _problem(
            report, "missing" if previous is None else "stale", "lighting_outdated",
            "Run termin bake-lighting again (" + ", ".join(reasons) + ").",
        )
        return None
    return geometry, triangles, layout


def bake_lighting(
    scene: str | Path, *, project: str | Path | None = None,
    quality: str | None = None, spacing: float | None = None, check: bool = False,
    bounces: int | None = None, force: bool = False, probes=(), normals=(),
    lightmap_density: float | None = None, lightmap_probes=(),
) -> dict:
    """Run in a dedicated SDK Python process. The result is the CLI's JSON report."""
    started = perf_counter()
    source = Path(scene).expanduser()
    report = {"file": str(source), "diagnostics": []}
    try:
        if check and force:
            raise ValueError("--check and --force are mutually exclusive")
        probes, normals, lightmap_probes = tuple(probes), tuple(normals), tuple(lightmap_probes)
        if normals and not probes:
            raise ValueError("--normal requires at least one --probe")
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
        inputs = _SceneInputs()
        with _open_scene(project_file, source, inputs) as (live, chain):
            if len(chain) > 1:
                report["chain"] = chain
            uid = live.uuid
            volumes = collect_volumes(live)
            defaults = previous.settings if previous and previous.scene_uuid == uid else {}
            density = lightmap_density if lightmap_density is not None else (
                0 if bounces == 0 else defaults.get("lightmap_density", 0))
            if bounces is None:
                bounces = defaults.get("bounces", 0) or (2 if density or volumes else 0)
            if volumes and bounces == 0:
                raise ValueError("LightProbeVolume requires directional probes. Use --bounces 1 to 4")
            settings = settings_for(
                quality if quality is not None else defaults.get("quality", "preview"),
                float(spacing if spacing is not None else defaults.get("spacing", 1.0)),
                bounces, density,
            )
            if lightmap_probes and not density:
                raise ValueError("--lightmap-probe needs a lightmap. Supply --lightmap-density or open a mapped scene.")
            prepared = _prepare(report, live, settings, previous, volumes, check=check, force=force)
            if prepared is None:
                return report
            geometry, triangles, layout = prepared
            timings = {"prepare": perf_counter() - started}
            surfaces = None
            if triangles is not None and settings["bounces"]:
                surface_start = perf_counter()
                surfaces = rasterize(project_file.parent, geometry.batches, settings["quality"], force=force, report=report)
                timings["surfaces"] = perf_counter() - surface_start
            geometry.batches.clear()
        if triangles is not None:
            values, sh, lightmap, bsp, local = trace_lighting(
                geometry, report["grid"], settings, surfaces, triangles, layout, volumes, timings=timings)
            result = Lighting(uid, settings, geometry.objects, report["grid"], values, geometry.sky,
                              sh=sh, lights=geometry.lights.manifest, lightmap=lightmap, bsp=bsp, volumes=local)
            report.update(result.summary())
            status = "baked"
        else:
            result = previous
            status = "current"
        report["probes"] = [result.sample(point, normals) for point in probes]
        if lightmap_probes:
            report["lightmap_probes"] = [result.lightmap.sample(geometry.objects, *args) for args in lightmap_probes]
        if status == "baked":
            write_start = perf_counter()
            result.write(path, before_publish=inputs.verify)
            timings["write"] = perf_counter() - write_start
            timings["total"] = perf_counter() - started
            report["timings_seconds"] = timings
        else:
            inputs.verify()
        report["storage"]["file_bytes"] = path.stat().st_size
        report.update(ok=True, status=status)
        return report
    except _SceneChanged as error:
        return _problem(report, "error", "scene_changed", str(error))
    except Exception as error:
        return _problem(report, "error", "bake_failed", f"{type(error).__name__}: {error}")


def _main() -> int:
    parser = argparse.ArgumentParser(
        prog="termin bake-lighting",
        description="Bake sky visibility and directional diffuse light from PBR surfaces and Mixed/Baked lights. "
                    "Existing settings are reused unless overridden.",
        epilog="JSON on stdout, logs on stderr. Exit 0 for current or baked, 1 for missing or stale, 2 for errors.",
    )
    parser.add_argument("scene", type=Path, help="Project-relative or absolute .scene path")
    parser.add_argument("--project", type=Path, help=".terminproj file or project directory (default: discover)")
    parser.add_argument("--quality", choices=["preview", "final"], help="32 or 256 rays per probe (default: preview)")
    parser.add_argument("--spacing", type=float, help="World probe spacing in metres (default: 1). "
                        "A LightProbeVolume sets its own local spacing and exterior blend.")
    parser.add_argument("--bounces", type=int, help="0 for sky visibility only, 1-4 for diffuse lighting. "
                        "Defaults to 2 with lightmaps or local probe volumes, otherwise 0.")
    parser.add_argument("--lightmap-density", type=float, metavar="TEXELS_PER_METRE",
                        help="Base density multiplied by each static MeshRenderer.lightmap_scale. "
                             "Zero density disables maps. Scale zero keeps the mesh as an occluder.")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--check", action="store_true", help="Check the inputs and existing result without writing")
    modes.add_argument("--force", action="store_true", help="Recompute even if the result is current or corrupt")
    parser.add_argument("--probe", action="append", type=float, nargs=3, metavar=("X", "Y", "Z"), dest="probes",
                        default=[], help="Report visibility and optional indirect RGB at a world position (repeatable)")
    parser.add_argument("--normal", action="append", type=float, nargs=3, metavar=("NX", "NY", "NZ"), dest="normals",
                        default=[], help="Evaluate each probe for this world-space surface normal (repeatable)")
    parser.add_argument("--lightmap-probe", action="append", nargs=5, dest="lightmap_probes", default=[],
                        metavar=("ENTITY", "SECTION", "TRIANGLE", "U", "V"),
                        help="Sample the map by UUID or unique name, zero-based indices and barycentric U,V (repeatable)")
    args = parser.parse_args()
    with reserve_json_output() as output:
        report = bake_lighting(**vars(args))
        print(json.dumps(report, allow_nan=False), file=output)
    return 0 if report["ok"] else 1 if report["status"] in {"missing", "stale"} else 2


if __name__ == "__main__":
    sys.exit(_main())

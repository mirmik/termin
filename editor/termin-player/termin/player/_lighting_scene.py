"""Scene inputs and CPU tracing for sky visibility and optional diffuse transport."""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import math
from time import perf_counter

import numpy as np

from termin.mesh import TcDrawMode
from termin.mesh.components import MeshComponent
from termin.player._lighting_lights import LightInputs
from termin.player._lighting_maps import Layout, Lightmap, SAMPLING_REVISION, section_counts
from termin.player._lighting_probes import LocalProbes, ProbeField, bsp_node_count, probe_atlas
from termin.render_components import MeshRenderer
from termin.player._lighting_surfaces import SurfaceBatch, SurfaceInputs, sky_radiance, surface_batches


def _static_meshes(scene):
    for renderer in scene.get_components_of_type("MeshRenderer"):
        # Queries include descendants, notably SkinnedMeshRenderer.
        if type(renderer) is not MeshRenderer or not renderer.bake_static or not renderer.enabled:
            continue
        entity = renderer.entity
        if not entity.enabled or not entity.visible:
            continue
        component = entity.get_component(MeshComponent)
        if component is None or not component.mesh.is_valid:
            raise ValueError(f"{entity.name} ({entity.uuid}): static renderer needs a valid MeshComponent")
        # Include the mesh-local offset as well as parent transforms, as in MeshRenderer.
        model = np.asarray(entity.model_matrix(), dtype=np.float32) @ np.asarray(
            component.get_mesh_offset_matrix().to_rows(), dtype=np.float32
        )
        if not np.isfinite(model).all():
            raise ValueError(f"{entity.name} ({entity.uuid}): non-finite world transform")
        yield entity, component, model, renderer


def _triangles(mesh, model: np.ndarray):
    positions = mesh.vertices
    indices = mesh.get_indices_buffer()
    if positions is None or indices is None:
        raise ValueError(f"cannot load positions and indices for mesh {mesh.uuid!r}")
    parts = []
    sections = []
    for section in mesh.submeshes:
        if not section.index_count:
            continue
        if section.draw_mode != TcDrawMode.TRIANGLES or section.index_count % 3:
            raise ValueError("only triangle submeshes can occlude the sky")
        start = section.first_index
        end = start + section.index_count
        if end > len(indices):
            raise ValueError("invalid submesh index range")
        parts.append(indices[start:end].astype(np.int64) + section.vertex_offset)
        sections.append((section.material_slot, section.index_count // 3))
    if not mesh.submesh_count and mesh.draw_mode == TcDrawMode.TRIANGLES:
        parts.append(indices)
        sections.append((0, len(indices) // 3))
    if not parts:
        raise ValueError("no triangle submeshes")
    flat = np.concatenate(parts)
    if not flat.size or flat.size % 3 or flat.min() < 0 or flat.max() >= len(positions):
        raise ValueError("invalid triangle indices")
    vertices = positions @ model[:3, :3].T + model[:3, 3]
    triangles = vertices[flat].reshape(-1, 3, 3)
    if not np.isfinite(triangles).all():
        raise ValueError("non-finite triangle coordinates")
    return triangles, flat.reshape(-1, 3), sections


def union_bounds(boxes) -> dict | None:
    boxes = list(boxes)
    if not boxes:
        return None
    return {
        "min": np.min([box["min"] for box in boxes], axis=0).tolist(),
        "max": np.max([box["max"] for box in boxes], axis=0).tolist(),
    }


@dataclass
class Geometry:
    objects: dict
    bounds: dict | None
    triangles: list[np.ndarray]
    batches: list[SurfaceBatch]
    sky: tuple[float, ...] | None
    lights: LightInputs

    @classmethod
    def collect(cls, scene, *, keep_triangles: bool = True, include_materials: bool = False,
                include_lightmaps: bool = False, estimate_layout: bool = False) -> Geometry:
        objects = {}
        buffers = []
        batches = []
        inputs = SurfaceInputs()
        meshes = _static_meshes(scene)
        if include_lightmaps:
            # UVs cover only the UUID-sorted receiver prefix. Rays and surface
            # patches also include the remaining, occluder-only triangles.
            meshes = sorted(meshes, key=lambda row: (row[3].lightmap_scale == 0, row[0].uuid))
        for entity, component, model, renderer in meshes:
            uid = entity.uuid
            if not uid or uid in objects:
                raise ValueError(f"{entity.name}: expected one static renderer per unique entity UUID")
            try:
                mesh = component.mesh.mesh
                if mesh is None:
                    raise ValueError("cannot load mesh geometry")
                if include_lightmaps and (not math.isfinite(renderer.lightmap_scale) or renderer.lightmap_scale < 0):
                    raise ValueError("Lightmap Scale must be finite and non-negative")
                if include_lightmaps and renderer.lightmap_scale > 0 and mesh.layout.find("lightmap_uv") is not None:
                    raise ValueError("lightmap_uv is reserved for generated lightmap coordinates")
                triangles, indices, sections = _triangles(mesh, model)
                if include_materials:
                    digest = hashlib.sha256()
                    for batch in surface_batches(renderer, mesh, model, indices, sections, triangles, inputs):
                        digest.update(batch.digest.encode())
                        if keep_triangles:
                            batches.append(batch)
            except (RuntimeError, ValueError, TypeError) as error:
                raise ValueError(f"{entity.name} ({uid}): {error}") from error
            points = triangles.reshape(-1, 3)
            objects[uid] = {
                "name": entity.name,
                "digest": hashlib.sha256(triangles.astype("<f4", copy=False)).hexdigest(),
                "triangles": len(triangles),
                "bounds": {"min": points.min(axis=0).tolist(), "max": points.max(axis=0).tolist()},
            }
            if include_materials:
                objects[uid]["surface_digest"] = digest.hexdigest()
            if include_lightmaps:
                if renderer.lightmap_scale != 1:
                    objects[uid]["lightmap_scale"] = renderer.lightmap_scale
                # Slot numbers may repeat. The section index is the draw identity.
                section_ids = [i for i, part in enumerate(mesh.submeshes) if part.index_count] or [0]
                objects[uid]["sections"] = [[i, slot, count] for i, (slot, count) in
                                           zip(section_ids, sections, strict=True)]
            if keep_triangles or estimate_layout:
                buffers.append(triangles)
        return cls(objects, union_bounds(obj["bounds"] for obj in objects.values()), buffers, batches,
                   sky_radiance(scene) if include_materials else None,
                   LightInputs.collect(scene) if include_materials else LightInputs())

    def triangle_soup(self) -> np.ndarray:
        result = np.concatenate(self.triangles, dtype=np.float32)
        self.triangles.clear()
        return result

    def changes(self, previous: dict) -> dict:
        changed, boxes = [], []
        for uid in sorted(self.objects.keys() | previous.keys()):
            old, new = previous.get(uid), self.objects.get(uid)
            surface_only = bool(old and new and old["digest"] == new["digest"])
            sections_changed = (surface_only and "sections" in old and "sections" in new
                                and old["sections"] != new["sections"])
            scale_changed = (surface_only and "sections" in old and "sections" in new
                             and old.get("lightmap_scale", 1) != new.get("lightmap_scale", 1))
            if surface_only and not sections_changed and not scale_changed and (self.sky is None or not old.get("surface_digest")
                                 or old["surface_digest"] == new["surface_digest"]):
                continue
            changed.append({
                "uuid": uid, "name": (new or old)["name"],
                "change": "modified" if old and new else "added" if new else "removed",
            })
            if surface_only:
                changed[-1]["reason"] = "lightmap_scale" if scale_changed else "sections" if sections_changed else "surface"
            boxes.extend(obj["bounds"] for obj in (old, new) if obj)
        return {"changed_entities": changed, "affected_bounds": union_bounds(boxes)}


def _trace_grid(geometry, visibility, surfaces, settings, grid, radius, timings):
    start_time = perf_counter()
    origin = np.asarray(grid["origin"], dtype=np.float32)
    spacing = grid["spacing"]
    nx, ny, nz = grid["size"]
    bias = min(0.001, spacing * 0.01)
    samples = settings["samples"]
    values = np.empty(grid["probes"], dtype=np.uint8)
    sh = np.empty((len(values), 4, 3), dtype=np.float32) if surfaces is not None else None
    # Keep temporary world coordinates bounded even for the finest atlas.
    for start in range(0, len(values), 65536):
        block = values[start:start + 65536]
        i = np.arange(start, start + len(block))
        points = np.column_stack((i % nx, (i // nx) % ny, i // (nx * ny))).astype(np.float32)
        points *= spacing
        points += origin
        normals = np.zeros_like(points)
        normals[:, 2] = 1
        sky = visibility.hemisphere(points, normals, samples=samples, radius=radius, bias=bias)
        block[:] = np.rint(sky * 255)
        if sh is not None:
            points[:, 2] += bias
            sh[start:start + len(block)] = visibility.indirect_sh(
                points, surfaces, geometry.sky, samples=samples, radius=radius, bias=bias, bounces=settings["bounces"],
                mixed=geometry.lights.mixed, baked=geometry.lights.baked,
            )
    bsp = None
    if sh is not None:
        sh = visibility.filter_indirect(sh.reshape(nz, ny, nx, 4, 3), grid["origin"], spacing, bias=bias)
    timings["probe_trace"] += perf_counter() - start_time
    if sh is not None:
        start_time = perf_counter()
        bsp = visibility.probe_bsp(grid["size"], grid["origin"], spacing, bias=bias)
        timings["probe_bsp"] += perf_counter() - start_time
    return values.reshape(nz, ny, nx), sh, bsp


def trace_lighting(geometry: Geometry, grid: dict, settings: dict, surfaces: np.ndarray | None,
                   triangles: np.ndarray, layout: Layout | None, volumes, *, timings: dict):
    from termin.lighting import StaticVisibility, trace_lightmap

    # A local grid refines only the receiver locations. All rays use the
    # complete BVH, full surface table, lights and at least the world radius.
    start_time = perf_counter()
    visibility = StaticVisibility(triangles)
    timings.update(bvh=perf_counter() - start_time, probe_trace=0.0, probe_bsp=0.0)
    radius = math.hypot(*grid["size"]) * grid["spacing"]
    values, sh, bsp = _trace_grid(geometry, visibility, surfaces, settings, grid, radius, timings)
    local = []
    for volume in volumes:
        g = volume.grid
        lo = np.minimum(g["origin"], geometry.bounds["min"])
        hi = np.maximum(np.asarray(g["origin"]) + np.asarray(g["size"]) * g["spacing"], geometry.bounds["max"])
        sky, coefficients, tree = _trace_grid(geometry, visibility, surfaces, settings, g,
                                              max(radius, math.hypot(*(hi - lo))), timings)
        local.append(LocalProbes(volume, ProbeField(g, sky, sh=coefficients, bsp=tree)))
    if local:
        # Include the actual visibility tree sizes before tracing the lightmap.
        grids = [(grid, bsp_node_count(bsp, grid))] + [(p.field.grid, p.field.node_count) for p in local]
        probe_atlas(grids, "sh1")
    lightmap = None
    if layout is not None:
        start_time = perf_counter()
        max_scale = max(obj.get("lightmap_scale", 1) for obj in geometry.objects.values())
        pixels, texels, sampling = trace_lightmap(
            visibility, triangles, layout.uv, (layout.width, layout.height), surfaces, geometry.sky,
            samples=settings["samples"], bounces=settings["bounces"], radius=radius,
            bias=min(0.001, 0.01 / (settings["lightmap_density"] * max_scale)),
            mixed=geometry.lights.mixed, baked=geometry.lights.baked,
            return_diagnostics=True, section_counts=section_counts(geometry.objects),
            occluder_triangles=len(triangles) - len(layout.uv),
        )
        lightmap = Lightmap(layout, pixels, texels, sampling=dict(sampling, revision=SAMPLING_REVISION))
        timings["lightmap"] = perf_counter() - start_time
    return values, sh, lightmap, bsp, local

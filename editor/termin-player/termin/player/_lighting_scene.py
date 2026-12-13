"""Scene inputs and CPU tracing for sky visibility and optional diffuse transport."""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import math

import numpy as np

from termin.mesh import TcDrawMode
from termin.mesh.components import MeshComponent
from termin.player._lighting_lights import LightInputs
from termin.render_components import MeshRenderer
from termin.player._lighting_surfaces import SurfaceBatch, SurfaceInputs, material_signature, sky_radiance, surface_batches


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


def static_layout(scene, *, include_materials: bool = False) -> tuple:
    """Cheap in-process change detector for editor events. No vertex data is read."""
    layout = []
    for entity, component, model, renderer in _static_meshes(scene):
        mesh = component.mesh
        item = (entity.uuid, mesh.uuid, mesh.version, component.mesh_revision, model.tobytes())
        if include_materials:
            slots = {part.material_slot for part in mesh.submeshes if part.index_count} or {0}
            item += tuple(material_signature(renderer.get_material_for_slot(slot), None) for slot in sorted(slots))
        layout.append(item)
    environment = (sky_radiance(scene), LightInputs.collect(scene).manifest) if include_materials else None
    return environment, tuple(sorted(layout))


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
    def collect(cls, scene, *, keep_triangles: bool = True, include_materials: bool = False) -> Geometry:
        objects = {}
        buffers = []
        batches = []
        inputs = SurfaceInputs()
        for entity, component, model, renderer in _static_meshes(scene):
            uid = entity.uuid
            if not uid or uid in objects:
                raise ValueError(f"{entity.name}: expected one static renderer per unique entity UUID")
            try:
                triangles, indices, sections = _triangles(component.mesh, model)
                if include_materials:
                    digest = hashlib.sha256()
                    for batch in surface_batches(renderer, component.mesh, model, indices, sections, triangles, inputs):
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
            if keep_triangles:
                buffers.append(triangles)
        return cls(objects, union_bounds(obj["bounds"] for obj in objects.values()), buffers, batches,
                   sky_radiance(scene) if include_materials else None,
                   LightInputs.collect(scene) if include_materials else LightInputs())

    def changes(self, previous: dict) -> dict:
        changed, boxes = [], []
        for uid in sorted(self.objects.keys() | previous.keys()):
            old, new = previous.get(uid), self.objects.get(uid)
            surface_only = bool(old and new and old["digest"] == new["digest"])
            if surface_only and (self.sky is None or not old.get("surface_digest")
                                 or old["surface_digest"] == new["surface_digest"]):
                continue
            changed.append({
                "uuid": uid, "name": (new or old)["name"],
                "change": "modified" if old and new else "added" if new else "removed",
            })
            if surface_only:
                changed[-1]["reason"] = "surface"
            boxes.extend(obj["bounds"] for obj in (old, new) if obj)
        return {"changed_entities": changed, "affected_bounds": union_bounds(boxes)}


def probe_grid(bounds: dict, spacing: float, *, directional: bool = False) -> dict:
    """Snap to a world lattice. Keep a one-cell margin around static geometry."""
    lower = [math.floor(x / spacing) - 1 for x in bounds["min"]]
    upper = [math.ceil(x / spacing) + 1 for x in bounds["max"]]
    size = [hi - lo + 1 for lo, hi in zip(lower, upper, strict=True)]
    nx, ny, nz = size
    layers = 4 if directional else 1
    if nz * layers > (4096 // nx) * (4096 // ny):
        raise ValueError(f"probe grid {nx} x {ny} x {nz} with {layers} layer(s) per slice exceeds the 4096² atlas. "
                         "Increase --spacing")
    origin = [i * spacing for i in lower]
    for x, n in zip(origin, size, strict=True):
        axis = np.asarray([x + i * spacing for i in range(n)], dtype=np.float32)
        if not np.isfinite(axis).all() or np.any(axis[1:] <= axis[:-1]):
            raise ValueError("probe spacing is outside float32 precision at these world coordinates")
    return {"size": size, "origin": origin, "spacing": spacing, "probes": nx * ny * nz}


def trace_lighting(geometry: Geometry, grid: dict, settings: dict, surfaces: np.ndarray | None):
    from termin.lighting import StaticVisibility

    visibility = StaticVisibility(np.concatenate(geometry.triangles))
    origin = np.asarray(grid["origin"], dtype=np.float32)
    spacing = grid["spacing"]
    nx, ny, nz = grid["size"]
    radius = math.hypot(nx, ny, nz) * spacing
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
    if sh is not None:
        sh = visibility.filter_indirect(sh.reshape(nz, ny, nx, 4, 3), grid["origin"], spacing, bias=bias)
    return values.reshape(nz, ny, nx), sh

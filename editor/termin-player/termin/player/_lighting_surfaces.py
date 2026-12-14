"""Camera-independent Standard PBR inputs and disposable per-section raster cache."""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path
import tempfile

import numpy as np

from termin.base import log
from termin.geombase import srgb_to_linear
from termin.graphics import tc_texture_ensure_loaded
from termin.materials import validate_bake_surface
from termin.mesh import TcAttribType


def sky_radiance(scene) -> tuple[float, ...]:
    """Cosine-weighted mean over the upper hemisphere, in linear space."""
    from termin.render import scene_render_state

    def linear(color):
        return np.asarray(srgb_to_linear(color).tolist()[:3])

    state = scene_render_state(scene)
    if state.skybox_type == "gradient":
        top = linear(state.skybox_top_srgb_color)
        horizon = linear(state.skybox_horizon_srgb_color)
        sky = horizon + (top - horizon) * (2 / (2 + state.skybox_top_exponent))
    else:
        sky = linear(state.skybox_srgb_color)
    radiance = (sky * linear(state.ambient_srgb_color) * state.ambient_intensity).astype(np.float32)
    if not np.isfinite(radiance).all() or np.any(radiance < 0):
        raise ValueError("baked sky requires finite non-negative ambient lighting")
    return tuple(radiance.tolist())


def _encode(data) -> bytes:
    def typed_value(value):
        return [type(value).__name__, value.tolist()]

    return json.dumps(data, default=typed_value, sort_keys=True, allow_nan=False, separators=(",", ":")).encode()


class SurfaceInputs:
    """Content hashes shared only within one snapshot of the scene."""

    def __init__(self):
        self._pixels = {}
        self._shaders = {}

    def pixels(self, texture):
        key = texture._image_key
        if key not in self._pixels:
            data = texture.source_pixels()
            if data is None:
                raise ValueError(f"texture {texture.name!r} has no CPU pixels for baked lighting")
            storage, raw = data
            self._pixels[key] = storage, hashlib.sha256(raw).hexdigest()
        return self._pixels[key]

    def shader(self, shader):
        key = shader.uuid, shader.version
        if key not in self._shaders:
            validate_bake_surface(shader)
            source = (shader.surface_producer, shader.surface_dependency_fingerprint())
            self._shaders[key] = hashlib.sha256(_encode(source)).hexdigest()
        return self._shaders[key]


def _texture_signature(texture, inputs: SurfaceInputs | None):
    if inputs and (not texture.is_valid or not tc_texture_ensure_loaded(texture)):
        raise ValueError(f"cannot load texture {texture.name!r} for baked lighting")
    current = texture.pinned()
    if not current.is_valid:
        if inputs:
            raise ValueError(f"cannot read texture {texture.name!r} for baked lighting")
        return (texture.uuid, texture._image_key)
    texture = current
    pixels = inputs.pixels(texture) if inputs else texture._image_key
    # Sampler state can change independently of the texture version.
    return (
        pixels, texture.width, texture.height, texture.channels, texture.encoding.name,
        texture.flip_x, texture.flip_y, texture.transpose, texture.mipmap,
        texture.address_u.name, texture.address_v.name, texture.min_filter.name,
        texture.mag_filter.name, texture.mip_filter.name,
    )


def material_signature(material, inputs: SurfaceInputs | None) -> bytes:
    """Use content on disk and cheap in-process stamps when watching live edits."""
    if material is None or not material.is_valid:
        raise ValueError("missing material for diffuse baking")
    material = material.read()
    if material is None:
        raise ValueError("missing material data for diffuse baking")
    phases = [phase for phase in material.phases if phase.phase_mark == "opaque"]
    if len(phases) != 1 or material.texture_sources:
        raise ValueError(f"{material.name!r} needs exactly one opaque phase and static textures")
    phase = phases[0]
    shader = phase.shader
    if not shader.is_valid:
        raise ValueError(f"{material.name!r} has no shader on its opaque phase")
    if inputs is None:
        source = (material.version, shader.uuid, shader.version)
    else:
        try:
            source = inputs.shader(shader)
        except ValueError as error:
            raise ValueError(f"{material.name!r} ({shader.name}): {error}") from error
    textures = {name: _texture_signature(tex, inputs) for name, tex in phase.textures.items()}
    return hashlib.sha256(_encode((source, phase.uniforms, textures))).digest()


def _attributes(mesh, model, indices, triangles) -> np.ndarray:
    layout = mesh.layout
    raw = mesh.get_vertices_buffer().reshape(-1, mesh.stride // 4)

    def read(name, size):
        attr = layout.find(name)
        if attr is None:
            return None
        if attr["type"] != TcAttribType.FLOAT32 or attr["size"] != size or attr["offset"] % 4:
            raise ValueError(f"bake requires float{size} for vertex attribute {name!r}")
        offset = attr["offset"] // 4
        return raw[:, offset:offset + size]

    matrix = model[:3, :3]
    det = np.linalg.det(matrix)
    if not det:
        raise ValueError("non-invertible world transform for baked surface normals")
    out = np.zeros((*triangles.shape[:2], 12), dtype=np.float32)
    out[:, :, :3] = triangles
    normal = read("normal", 3)
    if normal is None:
        face = np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0])
        out[:, :, 3:6] = face[:, None, :] * np.sign(det)
    else:
        out[:, :, 3:6] = (normal @ np.linalg.inv(matrix))[indices]
    normals = out[:, :, 3:6]
    length = np.linalg.norm(normals, axis=-1, keepdims=True)
    if np.any(length == 0):
        raise ValueError("zero-length surface normal")
    normals /= length
    uv = read("uv", 2)
    if uv is not None:
        out[:, :, 6:8] = uv[indices]
    tangent = read("tangent", 4)
    if tangent is not None:
        out[:, :, 8:11] = (tangent[:, :3] @ matrix.T)[indices]
        out[:, :, 11] = tangent[:, 3][indices] * np.sign(det)
    if not np.isfinite(out).all():
        raise ValueError("non-finite surface vertex attributes")
    return out


@dataclass
class SurfaceBatch:
    name: str
    material: object
    vertices: np.ndarray
    digest: str


def surface_batches(renderer, mesh, model, indices, sections, triangles, inputs):
    vertices = _attributes(mesh, model, indices, triangles)
    start = 0
    for slot, count in sections:
        material = renderer.get_material_for_slot(slot)
        data = vertices[start:start + count]
        digest = hashlib.sha256(b"termin-bake-surface-v1")
        digest.update(data.astype("<f4", copy=False))
        digest.update(material_signature(material, inputs))
        yield SurfaceBatch(f"{renderer.entity.name} (slot {slot})", material, data, digest.hexdigest())
        start += count


def _read_cache(path, data) -> bool:
    try:
        with path.open("rb") as stream:
            checksum = stream.read(32)
            if (stream.readinto(data) == data.nbytes and not stream.read(1)
                    and checksum == hashlib.sha256(data).digest()):
                return True
    except FileNotFoundError:
        return False
    log.warn(f"[BakeLighting] Rebuilding corrupt surface cache {path}")
    return False


def _write_cache(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete_on_close=False) as tmp:
        tmp.write(hashlib.sha256(data).digest())
        tmp.write(data)
        tmp.close()
        Path(tmp.name).replace(path)


def rasterize(project_root: Path, batches, quality: str, *, force: bool, report: dict) -> np.ndarray:
    """Keep triangle order identical to the BVH. Limit the table to 192 MiB."""
    total = sum(len(batch.vertices) for batch in batches)
    resolution = min(8 if quality == "preview" else 16, math.isqrt(4194304 // total))
    if not resolution:
        raise ValueError("surface bake exceeds 4194304 static triangles")
    table = np.empty((total, resolution, resolution, 12), dtype="<f4")
    cache = project_root / ".termin" / "lighting-cache"
    baker = None
    start = 0
    report.update(surface_resolution=resolution, surface_batches=len(batches), surface_cache_hits=0)
    for batch in batches:
        path = cache / f"{batch.digest}-{resolution}.bin"
        data = table[start:start + len(batch.vertices)]
        start += len(data)
        if not force and _read_cache(path, data):
            report["surface_cache_hits"] += 1
            continue
        if baker is None:
            from termin.render_passes import SurfaceBakePass
            from termin.shader_runtime import configure_project_shader_runtime

            baker = SurfaceBakePass()
            if not configure_project_shader_runtime(project_root, label="surface bake", render_engine=baker):
                raise RuntimeError("could not configure project shader artifacts for surface baking")
        step = 512 * 512 // resolution**2
        try:
            for index in range(0, len(data), step):
                data[index:index + step] = baker.bake(batch.material, batch.vertices[index:index + step], resolution)
        except (ValueError, RuntimeError) as error:
            raise ValueError(f"{batch.name}: {error}") from error
        _write_cache(path, data)
    return table

"""Versioned, deterministic sidecar for one saved source scene."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass, field
import hashlib
import json
import math
import os
from pathlib import Path
import tempfile
import zlib

import numpy as np

from termin.player._lighting_scene import probe_grid, union_bounds
from termin.player._lighting_lights import light_counts
from termin.player._lighting_maps import Lightmap
from termin.project_modules.runtime_scene import lighting_path as lighting_path


_SKY_ONLY = b"TERMIN-LIGHTING 1\n"
_ISOTROPIC = b"TERMIN-LIGHTING 2\n"
_DIRECTIONAL = b"TERMIN-LIGHTING 3\n"
_MAPPED_RAW = b"TERMIN-LIGHTING 4\n"
_MAPPED = b"TERMIN-LIGHTING 5\n"
_BSP = b"TERMIN-LIGHTING 6\n"
_BSP_NODE = np.dtype([("plane", "<f4", (4,)), ("negative", "<u4"), ("positive", "<u4")])
_BSP_LIMIT = 4194304 - 256
_BSP_DEPTH = 16
_HEADER_LIMIT = 16 * 1024 * 1024
_SAMPLES = {"preview": 32, "final": 256}


def _read_payload(stream, magic: bytes, path: Path) -> bytes:
    # SH packs four atlas slices per Z layer, so 25 bytes per SH probe
    # still fit within the upper bound for a single RGB atlas.
    limit = 4096 * 4096 * (1 if magic == _SKY_ONLY else 7)
    if magic in (_MAPPED_RAW, _MAPPED, _BSP):
        # RGBA16F texels and at most 4M triangles with float2 per corner.
        limit += 4096 * 4096 * 8 + 4194304 * 24
    if magic == _BSP:
        limit += 4194304 * 4 + _BSP_LIMIT * _BSP_NODE.itemsize
    compressed = magic in (_MAPPED, _BSP)
    length = os.fstat(stream.fileno()).st_size - stream.tell()
    # Leave room for deflate overhead on incompressible input. Check the
    # decompressed size separately, independent of any file-supplied metadata.
    if not 0 <= length <= (limit + limit // 100 if compressed else limit):
        raise ValueError(f"{path}: lighting payload exceeds atlas limits")
    data = stream.read(length)
    if not compressed:
        return data
    decoder = zlib.decompressobj()
    try:
        payload = decoder.decompress(data, limit + 1)
    except zlib.error as error:
        raise ValueError(f"{path}: invalid compressed lighting payload ({error})") from error
    if len(payload) > limit or not decoder.eof or decoder.unused_data:
        raise ValueError(f"{path}: invalid compressed lighting payload size or stream boundary")
    return payload


def settings_for(quality: str, spacing: float, bounces: int = 0, lightmap_density: float = 0) -> dict:
    if quality not in _SAMPLES:
        raise ValueError("quality must be preview or final")
    if not math.isfinite(spacing) or spacing <= 0 or not np.finfo(np.float32).tiny <= spacing <= np.finfo(np.float32).max:
        raise ValueError("--spacing must be a positive finite distance in scene units")
    if type(bounces) is not int or not 0 <= bounces <= 4:
        raise ValueError("--bounces must be an integer from 0 to 4")
    if not math.isfinite(lightmap_density) or lightmap_density < 0:
        raise ValueError("--lightmap-density must be a non-negative finite number of texels per metre")
    settings = {"quality": quality, "spacing": spacing, "samples": _SAMPLES[quality], "bounces": bounces}
    if lightmap_density:
        if not bounces:
            raise ValueError("--lightmap-density requires --bounces 1 to 4")
        settings["lightmap_density"] = float(lightmap_density)
    return settings


def _checked_bounds(objects: dict) -> dict:
    if not isinstance(objects, dict) or not objects:
        raise ValueError("expected static meshes")
    for uid, obj in objects.items():
        if not uid or not isinstance(obj["name"], str) or not isinstance(obj["digest"], str):
            raise ValueError("invalid static mesh identity")
        box = np.asarray([obj["bounds"]["min"], obj["bounds"]["max"]], dtype=float)
        if box.shape != (2, 3) or not np.isfinite(box).all() or np.any(box[0] > box[1]):
            raise ValueError(f"invalid bounds for {uid}")
    return union_bounds(obj["bounds"] for obj in objects.values())


def _bsp_views(data: bytes, grid: dict) -> tuple[np.ndarray, np.ndarray]:
    """Validate packed cell roots and child-first split nodes without unpacking Python objects."""
    offset = grid["probes"] * 4
    count, leftover = divmod(len(data) - offset, _BSP_NODE.itemsize)
    if leftover or not 0 <= count <= _BSP_LIMIT:
        raise ValueError("invalid probe BSP size")
    roots = np.frombuffer(data, dtype="<u4", count=grid["probes"]).reshape(grid["size"][::-1])
    nodes = np.frombuffer(data, dtype=_BSP_NODE, offset=offset)
    if np.any(roots >= 256 + count):
        raise ValueError("invalid probe BSP root reference")
    if any(n > 1 and np.any(roots.take(-1, axis=k) != 255) for k, n in enumerate(roots.shape)):
        raise ValueError("invalid probe BSP boundary padding")
    nx, ny, nz = grid["size"]
    columns = 4096 // nx
    rows = (4 * nz + columns - 1) // columns
    if 3 * count > (4096 - rows * ny) * columns * nx:
        raise ValueError("probe visibility exceeds the 4096² atlas. Increase --spacing")
    if not np.isfinite(nodes["plane"]).all():
        raise ValueError("nonfinite probe BSP plane")
    negative, positive = nodes["negative"], nodes["positive"]
    parents = np.arange(256, 256 + count, dtype=np.uint32)
    if np.any(negative >= parents) or np.any(positive >= parents):
        raise ValueError("invalid probe BSP child reference")
    # References below 256 are leaf masks. Each pass eliminates nodes whose
    # longest remaining path is one split, including shared subtrees.
    active = np.zeros(256 + count, dtype=bool)
    active[256:] = True
    for _ in range(_BSP_DEPTH):
        active[256:] = active[negative] | active[positive]
        if not active.any():
            return roots, nodes
    raise ValueError("probe BSP exceeds maximum depth")


@dataclass
class Lighting:
    scene_uuid: str
    settings: dict
    objects: dict
    grid: dict
    values: np.ndarray
    sky: tuple[float, ...] | None = None
    indirect: np.ndarray | None = None
    sh: np.ndarray | None = None
    lights: dict = field(default_factory=dict)
    lightmap: Lightmap | None = None
    _scale: np.ndarray | None = field(default=None, repr=False)
    bsp: bytes | None = field(default=None, repr=False)
    _roots: np.ndarray | None = field(default=None, init=False, repr=False)
    _nodes: np.ndarray | None = field(default=None, init=False, repr=False)

    @property
    def representation(self) -> str:
        return "sh1" if self.sh is not None else "rgb" if self.indirect is not None else "sky"

    def summary(self) -> dict:
        result = {"settings": self.settings, "grid": self.grid, "representation": self.representation,
                  "lights": light_counts(self.lights)}
        if self.bsp is not None:
            result["probe_visibility"] = {"nodes": len(self._nodes), "bytes": len(self.bsp),
                                          "masked_cells": int(np.count_nonzero(self._roots != 255))}
        if self.lightmap is not None:
            result["lightmap"] = self.lightmap.summary(self.objects, self.settings["lightmap_density"])
        return result

    def __post_init__(self):
        if self.bsp is not None:
            if self.sh is None or self.values.shape != tuple(self.grid["size"][::-1]):
                raise ValueError("probe BSP requires a matching directional grid")
            self._roots, self._nodes = _bsp_views(self.bsp, self.grid)
        if ((self.lightmap is not None) != ("lightmap_density" in self.settings)
                or (self.lightmap is not None and self.sh is None)):
            raise ValueError("lightmaps require matching density and directional probes")
        if self.settings["bounces"] == 0:
            if self.indirect is not None or self.sky is not None or self.sh is not None or self.lights:
                raise ValueError("unexpected indirect lighting for sky-only bake")
            return
        if (self.sky is None or len(self.sky) != 3 or not all(math.isfinite(x) and x >= 0 for x in self.sky)
                or not all(obj.get("surface_digest") for obj in self.objects.values())):
            raise ValueError("invalid sky or missing surface signatures for diffuse bake")
        if self.sh is not None:
            if (self.indirect is not None or self.sh.shape != self.values.shape + (4, 3)
                    or not np.isfinite(self.sh).all() or self.sh[..., 0, :].min() < 0):
                raise ValueError("invalid directional lighting coefficients")
            light_counts(self.lights)
            if self._scale is None:
                # Use powers of two to keep the conversion to/from signed half
                # exact apart from one rounding, even for very bright lights.
                flat = self.sh.reshape(-1, 3)
                peak = np.maximum(flat.max(axis=0), -flat.min(axis=0))
                self._scale = np.ldexp(np.ones(3, dtype=np.float32), np.maximum(0, np.frexp(peak)[1] - 15))
                packed = self._pack_sh()
                self.sh = packed.astype(np.float32)
                self.sh *= self._scale
                if not np.isfinite(self.sh).all():
                    raise ValueError("directional lighting exceeds float32 range")
            return
        if (self.lights or self.indirect is None or self.indirect.shape != self.values.shape + (3,)
                or not np.isfinite(self.indirect).all() or self.indirect.min() < 0
                or self.indirect.max() > np.finfo(np.float16).max):
            raise ValueError("invalid indirect lighting or radiance exceeds RGB16F range")
        # Round before answering probes so the first bake and later checks agree.
        self.indirect = self.indirect.astype("<f2", copy=False).astype(np.float32)

    def _pack_sh(self) -> np.ndarray:
        result = np.empty(self.sh.shape, dtype="<f2")
        np.divide(self.sh, self._scale, out=result)
        return result

    def write(self, path: Path, *, before_publish: Callable[[], None] | None = None) -> None:
        info = {
            "scene_uuid": self.scene_uuid, "settings": self.settings, "objects": self.objects, "grid": self.grid,
            "sky": self.sky,
        }
        if self.sh is not None:
            info.update(lights=self.lights, scale=self._scale.tolist())
        if self.bsp is not None:
            info["bsp_nodes"] = len(self._nodes)
        if self.lightmap is not None:
            info["lightmap"] = self.lightmap.header()
        header = json.dumps(info, sort_keys=True, separators=(",", ":"), allow_nan=False).encode("utf-8") + b"\n"
        if len(header) > _HEADER_LIMIT:
            raise ValueError("lighting metadata exceeds 16 MiB")
        checksum = hashlib.sha256(header)
        parts = [self.values]
        if self.indirect is not None:
            parts.append(self.indirect.astype("<f2"))
        if self.sh is not None:
            parts.append(self._pack_sh())
        if self.bsp is not None:
            parts.append(self.bsp)
        if self.lightmap is not None:
            parts.extend((self.lightmap.layout.uv.astype("<f4", copy=False), self.lightmap.packed()))
        for data in parts:
            checksum.update(data)
        # One rename publishes both the geometry signatures and the matching samples.
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".lighting-", delete_on_close=False) as tmp:
            magic = _DIRECTIONAL if self.sh is not None else _ISOTROPIC
            if self.lightmap is not None:
                magic = _MAPPED
            if self.bsp is not None:
                magic = _BSP
            tmp.write(magic)
            tmp.write(checksum.digest())
            tmp.write(header)
            if magic not in (_MAPPED, _BSP):
                for data in parts:
                    tmp.write(data)
            else:
                # The atlas contains large empty areas and repeated borders.
                # Stream the arrays separately to avoid copying the full atlas.
                encoder = zlib.compressobj(level=1)
                for data in parts:
                    tmp.write(encoder.compress(data))
                tmp.write(encoder.flush())
            tmp.close()
            if before_publish is not None:
                before_publish()
            Path(tmp.name).replace(path)

    @classmethod
    def read(cls, path: Path) -> Lighting | None:
        try:
            stream = path.open("rb")
        except FileNotFoundError:
            return None
        with stream:
            magic = stream.readline(len(_DIRECTIONAL) + 1)
            if magic not in (_BSP, _MAPPED, _MAPPED_RAW, _DIRECTIONAL, _ISOTROPIC, _SKY_ONLY):
                raise ValueError(f"{path}: unsupported lighting format")
            expected = stream.read(32)
            header = stream.readline(_HEADER_LIMIT + 1)
            if len(header) > _HEADER_LIMIT or not header.endswith(b"\n"):
                raise ValueError(f"{path}: invalid lighting header size")
            payload = _read_payload(stream, magic, path)
        checksum = hashlib.sha256(header)
        checksum.update(payload)
        if checksum.digest() != expected:
            raise ValueError(f"{path}: lighting checksum mismatch")
        try:
            info = json.loads(header)
            options = info["settings"]
            if magic == _SKY_ONLY:
                options["bounces"] = 0
            settings = settings_for(options["quality"], options["spacing"], options["bounces"],
                                    options.get("lightmap_density", 0))
            objects = info["objects"]
            bounds = _checked_bounds(objects)
            mapped = magic in (_MAPPED_RAW, _MAPPED) or (magic == _BSP and "lightmap" in info)
            directional = mapped or magic in (_DIRECTIONAL, _BSP)
            grid = probe_grid(bounds, settings["spacing"], directional=directional)
            count = grid["probes"]
            expected_size = count * (25 if directional else 7 if settings["bounces"] else 1)
            if not info["scene_uuid"] or options != settings or grid != info["grid"]:
                raise ValueError("inconsistent scene, grid or sample count")
            bsp = None
            if magic == _BSP:
                nodes = info["bsp_nodes"]
                if type(nodes) is not int or not 0 <= nodes <= _BSP_LIMIT:
                    raise ValueError("invalid probe BSP node count")
                offset = expected_size
                expected_size += count * 4 + nodes * _BSP_NODE.itemsize
                if len(payload) < expected_size:
                    raise ValueError("truncated probe BSP payload")
                bsp = payload[offset:expected_size]
            lightmap = None
            if mapped:
                lightmap = Lightmap.read(info["lightmap"], objects, payload, expected_size)
            elif len(payload) != expected_size:
                raise ValueError("inconsistent lighting sample count")
            values = np.frombuffer(payload, dtype=np.uint8, count=count).reshape(grid["size"][::-1])
            if lightmap is not None or bsp is not None:
                # The small visibility grid should not pin the whole payload.
                values = values.copy()
            if directional:
                scale = np.asarray(info["scale"], dtype=np.float32)
                if scale.shape != (3,) or not np.isfinite(scale).all() or scale.min() < 1:
                    raise ValueError("invalid SH scale")
                sh = np.frombuffer(payload, dtype="<f2", count=count * 12, offset=count).reshape(*values.shape, 4, 3)
                return cls(info["scene_uuid"], settings, objects, grid, values, tuple(info["sky"]),
                           sh=sh * scale, lights=info["lights"], lightmap=lightmap, _scale=scale, bsp=bsp)
            sky, rgb = None, None
            if settings["bounces"]:
                sky = tuple(info["sky"])
                rgb = np.frombuffer(payload, dtype="<f2", offset=count).reshape((*grid["size"][::-1], 3))
            return cls(info["scene_uuid"], settings, objects, grid, values, sky, rgb)
        except (KeyError, TypeError, ValueError, AttributeError, OverflowError) as error:
            raise ValueError(f"{path}: invalid lighting data ({error})") from error

    def _interpolate(self, p, last, lo=None, mask=255):
        """Trilinearly sample signed coefficients before applying the receiver normal."""
        coefficients = np.zeros((4, 3))
        if lo is None:
            lo = p.astype(int)
        hi = np.minimum(lo + 1, last)
        delta = p - lo
        if mask != 255:
            # Keep a visible corner eligible even on a blocked grid vertex.
            delta = np.clip(delta, 1e-4, 1 - 1e-4)
        value = 0.0
        total = 0.0
        for bits in np.ndindex(2, 2, 2):
            if not (mask & (1 << (bits[0] + 2 * bits[1] + 4 * bits[2]))):
                continue
            x, y, z = np.where(bits, hi, lo)
            weight = np.prod(np.where(bits, delta, 1 - delta))
            total += weight
            value += float(weight * self.values[z, y, x] / 255)
            if self.sh is not None:
                coefficients += weight * self.sh[z, y, x]
            elif self.indirect is not None:
                coefficients[0] += weight * self.indirect[z, y, x]
        if mask != 255 and total > 0:
            return value / total, coefficients / total
        return value, coefficients

    def _surface(self, p, n, last):
        biased = np.clip(p + 0.5 * n, 0, last)
        if self._roots is None:
            return self._interpolate(biased, last)
        # Resolve plane ties on the receiver side. The half-step used in
        # open space could jump right through a thin wall.
        q = np.clip(p + 1e-5 * n, 0, last)
        maximum = np.maximum(0, last - 1)
        cell = np.minimum(q.astype(int), maximum)
        ref = int(self._roots[tuple(cell[::-1])])
        if ref == 255:
            # Match the atlas's boundary flags. The same vertex always
            # gets the same weight, whichever side we approach it from.
            delta = q - cell
            boundary = 0.0
            for bits in np.ndindex(2, 2, 2):
                vertex = np.minimum(cell + bits, last)
                incident = tuple(slice(max(0, v - 1), v + 1) for v in vertex[::-1])
                if np.any(self._roots[incident] != 255):
                    boundary += np.prod(np.where(bits, delta, 1 - delta))
            t = np.clip(1 - boundary, 0, 1)
            bias = 1e-5 + (0.5 - 1e-5) * t * t * (3 - 2 * t)
            return self._interpolate(np.clip(p + bias * n, 0, last), last)
        while ref >= 256:
            node = self._nodes[ref - 256]
            plane = node["plane"]
            side = plane[:3] @ (q - cell) + plane[3]
            ref = int(node["positive" if side >= 0 else "negative"])
        return self._interpolate(q, last, cell, ref)

    def sample(self, position, normals=()) -> dict:
        point = np.asarray(position, dtype=float)
        if point.shape != (3,) or not np.isfinite(point).all():
            raise ValueError("expected three finite coordinates for --probe")
        p = (point - self.grid["origin"]) / self.grid["spacing"]
        last = np.asarray(self.grid["size"]) - 1
        inside = bool(np.all((p >= 0) & (p <= last)))
        value, coefficients = self._interpolate(p, last) if inside else (1.0, np.zeros((4, 3)))
        result = {"position": point.tolist(), "inside": inside, "sky_visibility": value}
        if self.indirect is not None or self.sh is not None:
            result["indirect_rgb"] = coefficients[0].tolist()
        directions = []
        for normal in normals:
            n = np.asarray(normal, dtype=float)
            if n.shape != (3,) or not np.isfinite(n).all() or not np.any(n):
                raise ValueError("--normal requires a nonzero, finite world-space direction")
            n = n / np.max(np.abs(n))
            n = n / math.hypot(*n)
            rgb = np.maximum(0, coefficients[0] + n @ coefficients[1:])
            # Keep raw point comparisons independent of the receiver bias.
            # Also report what sample_baked_lighting reads at a surface.
            surface_sky, surface_rgb = value, rgb
            if self.sh is not None and inside:
                surface_sky, c = self._surface(p, n, last)
                surface_rgb = np.maximum(0, c[0] + n @ c[1:])
            directions.append({"normal": n.tolist(), "diffuse_rgb": rgb.tolist(),
                               "surface_rgb": surface_rgb.tolist(), "surface_sky_visibility": surface_sky})
        if directions:
            result["directions"] = directions
        return result

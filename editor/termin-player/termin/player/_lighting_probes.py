"""Spatial probe grids, atlas planning and the CPU reference for receiver sampling."""

from __future__ import annotations

from dataclasses import dataclass, field
import math

import numpy as np

from termin.render import BakedLighting


_BSP_NODE = np.dtype([("plane", "<f4", (4,)), ("negative", "<u4"), ("positive", "<u4")])
_BSP_LIMIT = 4194304 - 256
_BSP_DEPTH = 16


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


@dataclass
class ProbeVolume:
    uuid: str
    name: str
    bounds: dict
    spacing: float
    blend_distance: float
    grid: dict = field(init=False)

    def __post_init__(self):
        if not isinstance(self.uuid, str) or not self.uuid or not isinstance(self.name, str):
            raise ValueError("invalid LightProbeVolume identity")
        if not all(type(x) in (float, int) and np.finfo(np.float32).tiny <= x <= np.finfo(np.float32).max
                   for x in (self.spacing, self.blend_distance)):
            raise ValueError(f"{self.name}: probe spacing and blend_distance must be positive finite distances")
        box = np.asarray([self.bounds["min"], self.bounds["max"]], dtype=float)
        if box.shape != (2, 3) or not np.isfinite(box).all() or np.any(box[1] <= box[0]):
            raise ValueError(f"{self.name}: LightProbeVolume needs a box with positive size")
        # World transforms are double precision. The native reader and the shader
        # both use floats, so even a valid probe lattice can enclose an empty box.
        with np.errstate(over="ignore"):
            gpu_box = box.astype(np.float32)
        if not np.isfinite(gpu_box).all() or np.any(gpu_box[1] <= gpu_box[0]):
            raise ValueError(f"{self.name}: LightProbeVolume bounds exceed float32 precision at these coordinates")
        # Leave one extra cell beyond the transition for normal-biased samples.
        outer = {"min": box[0] - self.blend_distance, "max": box[1] + self.blend_distance}
        try:
            self.grid = probe_grid(outer, self.spacing, directional=True)
        except (ValueError, OverflowError) as error:
            raise ValueError(f"{self.name}: invalid LightProbeVolume grid ({error})") from error

    def metadata(self):
        return {"uuid": self.uuid, "name": self.name, "bounds": self.bounds, "grid": self.grid,
                "blend_distance": self.blend_distance}

    def weight(self, point):
        outside = np.maximum(self.bounds["min"] - point, point - self.bounds["max"])
        t = float(np.clip(np.max(outside) / self.blend_distance, 0, 1))
        return 1 - t * t * (3 - 2 * t)


def collect_volumes(scene) -> list[ProbeVolume]:
    volumes = []
    for component in scene.get_components_of_type("LightProbeVolume"):
        e = component.entity
        if not component.enabled or not e.enabled:
            continue
        box = component.world_bounds()
        bounds = {"min": list(box.min_point), "max": list(box.max_point)}
        volumes.append(ProbeVolume(e.uuid, e.name, bounds, component.spacing, component.blend_distance))
    volumes.sort(key=lambda volume: (volume.spacing, volume.uuid))
    if len({v.uuid for v in volumes}) != len(volumes):
        raise ValueError("expected at most one LightProbeVolume per unique entity UUID")
    return volumes


def probe_atlas(grids, representation):
    """Use exactly the same packing algorithm as the render device at its 4096 limit."""
    layers = 4 if representation == "sh1" else 1
    inputs = [(g["size"][0], g["size"][1], layers * g["size"][2], n) for g, n in grids]
    width, height = BakedLighting.probe_atlas_size(inputs)
    return {"size": [width, height], "probes": sum(g["probes"] for g, _ in grids),
            "gpu_bytes": width * height * (1 if representation == "sky" else 8)}


def bsp_node_count(data: bytes, grid: dict) -> int:
    count, leftover = divmod(len(data) - grid["probes"] * 4, _BSP_NODE.itemsize)
    if leftover or not 0 <= count <= _BSP_LIMIT:
        raise ValueError("invalid probe BSP size")
    return count


def _bsp_views(data: bytes, grid: dict) -> tuple[np.ndarray, np.ndarray]:
    """Validate packed cell roots and child-first split nodes without unpacking Python objects."""
    offset = grid["probes"] * 4
    count = bsp_node_count(data, grid)
    roots = np.frombuffer(data, dtype="<u4", count=grid["probes"]).reshape(grid["size"][::-1])
    nodes = np.frombuffer(data, dtype=_BSP_NODE, offset=offset)
    if np.any(roots >= 256 + count):
        raise ValueError("invalid probe BSP root reference")
    if any(n > 1 and np.any(roots.take(-1, axis=k) != 255) for k, n in enumerate(roots.shape)):
        raise ValueError("invalid probe BSP boundary padding")
    nx, ny, nz = grid["size"]
    columns = 4096 // nx
    rows = (4 * nz + columns - 1) // columns
    if 3 * count > (4096 - rows * ny) * 4096:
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
class ProbeField:
    grid: dict
    values: np.ndarray
    indirect: np.ndarray | None = None
    sh: np.ndarray | None = None
    _scale: np.ndarray | None = field(default=None, repr=False)
    bsp: bytes | None = field(default=None, repr=False)
    _roots: np.ndarray | None = field(default=None, init=False, repr=False)
    _nodes: np.ndarray | None = field(default=None, init=False, repr=False)

    @property
    def representation(self) -> str:
        return "sh1" if self.sh is not None else "rgb" if self.indirect is not None else "sky"

    def visibility_summary(self):
        return {"nodes": len(self._nodes), "bytes": len(self.bsp),
                "masked_cells": int(np.count_nonzero(self._roots != 255))}

    @property
    def node_count(self):
        return 0 if self._nodes is None else len(self._nodes)

    def __post_init__(self):
        if self.values.shape != tuple(self.grid["size"][::-1]) or self.values.dtype != np.uint8:
            raise ValueError("sky visibility requires a matching uint8 grid")
        if self.bsp is not None:
            if self.sh is None:
                raise ValueError("probe BSP requires a matching directional grid")
            self._roots, self._nodes = _bsp_views(self.bsp, self.grid)
        if self.sh is not None:
            if (self.indirect is not None or self.sh.shape != self.values.shape + (4, 3)
                    or not np.isfinite(self.sh).all() or self.sh[..., 0, :].min() < 0):
                raise ValueError("invalid directional lighting coefficients")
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
        if self.indirect is None:
            return
        if (self.indirect.shape != self.values.shape + (3,)
                or not np.isfinite(self.indirect).all() or self.indirect.min() < 0
                or self.indirect.max() > np.finfo(np.float16).max):
            raise ValueError("invalid indirect lighting or radiance exceeds RGB16F range")
        # Round before answering probes so the first bake and later checks agree.
        self.indirect = self.indirect.astype("<f2", copy=False).astype(np.float32)

    def _pack_sh(self) -> np.ndarray:
        result = np.empty(self.sh.shape, dtype="<f2")
        np.divide(self.sh, self._scale, out=result)
        return result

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

    def sample_grid(self, position, normals=()) -> dict:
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


@dataclass
class LocalProbes:
    volume: ProbeVolume
    field: ProbeField

    def __post_init__(self):
        if self.volume.grid != self.field.grid or self.field.bsp is None:
            raise ValueError("local probe samples need a matching directional grid with visibility")

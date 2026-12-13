"""Lightmap atlas. Bind corners in UUID, nonempty submesh, triangle, vertex order."""

from __future__ import annotations

from dataclasses import dataclass

import numpy as np


def _positive(value, maximum):
    if type(value) is not int or not 1 <= value <= maximum:
        raise ValueError(f"expected a lightmap count from 1 to {maximum}")
    return value


def _triangle_count(objects):
    total = 0
    for obj in objects.values():
        previous = -1
        count = 0
        for index, slot, triangles in obj["sections"]:
            if type(index) is not int or index <= previous or type(slot) is not int or slot < 0:
                raise ValueError("invalid lightmap section identity")
            count += _positive(triangles, 4194304)
            previous = index
        if not count or count != obj["triangles"]:
            raise ValueError("inconsistent lightmap section triangle counts")
        total += count
    return _positive(total, 4194304)


@dataclass
class Layout:
    width: int
    height: int
    charts: int
    uv: np.ndarray

    def summary(self, objects, density, texels=None):
        return {"size": [self.width, self.height], "charts": self.charts, "texels": texels,
                "density": density, "instances": len(objects),
                "sections": sum(len(obj["sections"]) for obj in objects.values())}

    def bindings(self, objects):
        start = 0
        for uid in sorted(objects):
            end = start + objects[uid]["triangles"]
            yield uid, self.uv[start:end].reshape(-1, 2)
            start = end


def prepare_layout(objects, triangles, density, previous, report):
    from termin.lighting import lightmap_layout

    total = _triangle_count(objects)
    if len(triangles) != total:
        raise ValueError("lightmap geometry does not match the section manifest")
    reusable = (previous is not None and previous.lightmap is not None
                and previous.settings["lightmap_density"] == density
                and objects.keys() == previous.objects.keys()
                and all(previous.objects[uid]["digest"] == obj["digest"]
                        and previous.objects[uid]["sections"] == obj["sections"] for uid, obj in objects.items()))
    if reusable:
        layout = previous.lightmap.layout
    else:
        counts = [n for uid in sorted(objects) for _, _, n in objects[uid]["sections"]]
        layout = Layout(*lightmap_layout(triangles, counts, density))
    report["lightmap_layout_reused"] = reusable
    report["lightmap"] = layout.summary(objects, density)
    return layout


@dataclass
class Lightmap:
    layout: Layout
    pixels: np.ndarray
    texels: int
    scale: np.ndarray | None = None

    def __post_init__(self):
        if (self.pixels.shape != (self.layout.height, self.layout.width, 4)
                or not np.isfinite(self.pixels).all() or self.pixels.min() < 0 or self.pixels[..., 0].max() > 1):
            raise ValueError("invalid lightmap samples")
        if self.scale is None:
            # Powers of two preserve the mantissa. Visibility always uses unit scale.
            peak = self.pixels.reshape(-1, 4).max(axis=0)
            self.scale = np.ldexp(np.ones(4, dtype=np.float32), np.maximum(0, np.frexp(peak)[1] - 15))
            self.pixels = self.packed() * self.scale
            if not np.isfinite(self.pixels).all():
                raise ValueError("lightmap exceeds float32 range")

    def packed(self):
        return np.divide(self.pixels, self.scale, out=np.empty(self.pixels.shape, dtype="<f2"))

    def header(self):
        return {"size": [self.layout.width, self.layout.height], "charts": self.layout.charts,
                "texels": self.texels, "scale": self.scale.tolist()}

    @classmethod
    def read(cls, header, objects, payload, offset):
        n = _triangle_count(objects)
        width, height = (_positive(x, 4096) for x in header["size"])
        charts = _positive(header["charts"], n)
        texels = _positive(header["texels"], width * height)
        scale = np.asarray(header["scale"], dtype=np.float32)
        if scale.shape != (4,) or scale[0] != 1 or scale.min() < 1 or not np.isfinite(scale).all():
            raise ValueError("invalid lightmap scale")
        if len(payload) != offset + n * 24 + width * height * 8:
            raise ValueError("inconsistent lightmap payload length")
        # A probe occupies 25 bytes. Own an aligned array for native draw and rebake.
        uv = np.frombuffer(payload, dtype="<f4", count=n * 6, offset=offset).reshape(n, 3, 2).copy()
        if not np.isfinite(uv).all() or uv.min() < 0 or uv.max() > 1:
            raise ValueError("invalid lightmap UVs")
        samples = np.frombuffer(payload, dtype="<f2", offset=offset + n * 24).reshape(height, width, 4)
        return cls(Layout(width, height, charts, uv), samples * scale, texels, scale)

    def sample(self, objects, entity, section, triangle, u, v):
        """Read a specific triangle by UUID or unique name. Inputs u,v are barycentric."""
        uid = entity
        if uid not in objects:
            matches = [key for key, obj in objects.items() if obj["name"] == entity]
            if len(matches) != 1:
                raise ValueError(f"--lightmap-probe needs a static entity UUID or unique name, got {entity!r}")
            uid = matches[0]
        section, triangle = int(section), int(triangle)
        u, v = float(u), float(v)
        if not (u >= 0 and v >= 0 and u + v <= 1):
            raise ValueError("--lightmap-probe requires u >= 0, v >= 0 and u + v <= 1")
        start = sum(obj["triangles"] for key, obj in objects.items() if key < uid)
        for index, material_slot, count in objects[uid]["sections"]:
            if index == section:
                slot = material_slot
                if not 0 <= triangle < count:
                    raise ValueError(f"--lightmap-probe triangle must be in [0, {count})")
                break
            start += count
        else:
            raise ValueError(f"--lightmap-probe unknown section {section} on {entity!r}")
        corners = self.layout.uv[start + triangle]
        if not np.any(corners):
            raise ValueError("--lightmap-probe cannot sample a collapsed triangle")
        weights = [1 - u - v, u, v]
        uv = weights @ corners
        size = np.array([self.layout.width, self.layout.height])
        p = np.clip(uv * size - 0.5, 0, size - 1)
        lo = p.astype(int)
        hi = np.minimum(lo + 1, size - 1)
        delta = p - lo
        value = np.zeros(4)
        for bits in np.ndindex(2, 2):
            x, y = np.where(bits, hi, lo)
            value += self.pixels[y, x] * np.prod(np.where(bits, delta, 1 - delta))
        return {"uuid": uid, "name": objects[uid]["name"], "section": section, "material_slot": slot,
                "triangle": triangle, "barycentric": weights, "uv": uv.tolist(),
                "sky_visibility": float(value[0]), "diffuse_rgb": value[1:].tolist()}

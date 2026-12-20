"""Lightmap atlas. Bind corners in UUID, nonempty submesh, triangle, vertex order."""

from __future__ import annotations

from dataclasses import dataclass
import math

import numpy as np


# Independent of the binary format and the chart layout. Revision 1 traced
# from a single centre and did not store any sampling data.
# Revision 3 matches bilinear samples across visible smooth chart seams.
# Revision 4 protects texels shared with occluded portions of a seam.
SAMPLING_REVISION = 4


def _positive(value, maximum):
    if type(value) is not int or not 1 <= value <= maximum:
        raise ValueError(f"expected a lightmap count from 1 to {maximum}")
    return value


def receivers(objects):
    """The receiver prefix of the BVH input, also the UV stream order."""
    return {uid: objects[uid] for uid in sorted(objects) if objects[uid].get("lightmap_scale", 1) > 0}


def _triangle_count(objects):
    total = 0
    mapped = 0
    for obj in objects.values():
        scale = obj.get("lightmap_scale", 1)
        if type(scale) not in (int, float) or not math.isfinite(scale) or scale < 0:
            raise ValueError("invalid lightmap scale on static mesh")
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
        if scale > 0:
            mapped += count
    _positive(total, 4194304)
    if not mapped:
        raise ValueError("no lightmap receivers. Increase Lightmap Scale on a static mesh or use --lightmap-density 0")
    return mapped


def _validate_sampling(sampling, width, height, texels, triangles):
    _positive(sampling["revision"], 65535)
    _positive(sampling["positions_per_texel"], 65535)
    counts = [sampling[key] for key in ("recovered_texels", "guarded_texels", "center_only_texels")]
    if any(type(n) is not int or n < 0 for n in counts) or sum(counts) > texels:
        raise ValueError("invalid lightmap sampling counters")
    if sampling["revision"] >= 3:
        samples = sampling["seam_samples"]
        if type(samples) is not int or samples < 0:
            raise ValueError("invalid lightmap seam sample count")
    examples = sampling["recoveries"]
    if not isinstance(examples, list) or len(examples) > 16:
        raise ValueError("invalid lightmap recovery list")
    for item in examples:
        _positive(item["texels"], counts[0])
        x, y = item["pixel"]
        point = np.asarray(item["position"], dtype=float)
        if (point.shape != (3,) or not np.isfinite(point).all() or
                any(type(i) is not int or not 0 <= i < limit
                    for i, limit in ((x, width), (y, height), (item["triangle"], triangles)))):
            raise ValueError("invalid lightmap recovery location")


def _locate_recovery(item, objects):
    # Convert the BVH input index to the same address as --lightmap-probe.
    triangle = item["triangle"]
    for uid, obj in receivers(objects).items():
        if triangle >= obj["triangles"]:
            triangle -= obj["triangles"]
            continue
        for section, slot, count in obj["sections"]:
            if triangle < count:
                return dict(item, uuid=uid, name=obj["name"], section=section, material_slot=slot, triangle=triangle)
            triangle -= count
    raise ValueError("unknown lightmap recovery triangle")


@dataclass
class Layout:
    width: int
    height: int
    charts: int
    uv: np.ndarray

    def summary(self, objects, density, texels=None):
        mapped = receivers(objects)
        result = {"size": [self.width, self.height], "charts": self.charts, "texels": texels,
                  "density": density, "instances": len(mapped), "occluders_only": len(objects) - len(mapped),
                  "sections": sum(len(obj["sections"]) for obj in mapped.values())}
        if any("lightmap_scale" in obj for obj in objects.values()):
            result["overrides"] = [
                {"uuid": uid, "name": obj["name"], "density": obj["lightmap_scale"] * density}
                for uid, obj in sorted(objects.items()) if "lightmap_scale" in obj
            ]
        return result

    def bindings(self, objects):
        start = 0
        for uid, obj in receivers(objects).items():
            end = start + obj["triangles"]
            yield uid, self.uv[start:end].reshape(-1, 2)
            start = end


def section_counts(objects):
    return [n for obj in receivers(objects).values() for _, _, n in obj["sections"]]


def prepare_layout(objects, triangles, density, previous, report):
    from termin.lighting import lightmap_layout

    count = _triangle_count(objects)
    if len(triangles) != sum(obj["triangles"] for obj in objects.values()):
        raise ValueError("lightmap geometry does not match the section manifest")
    mapped = receivers(objects)
    previous_mapped = receivers(previous.objects) if previous is not None and previous.lightmap else {}
    reusable = (previous is not None and previous.lightmap is not None
                and previous.settings["lightmap_density"] == density
                and mapped.keys() == previous_mapped.keys()
                and all(previous.objects[uid]["digest"] == obj["digest"]
                        and previous.objects[uid].get("lightmap_scale", 1) == obj.get("lightmap_scale", 1)
                        and previous.objects[uid]["sections"] == obj["sections"] for uid, obj in mapped.items()))
    if reusable:
        layout = previous.lightmap.layout
    else:
        scales = [obj.get("lightmap_scale", 1) for obj in mapped.values() for _ in obj["sections"]]
        layout = Layout(*lightmap_layout(triangles[:count], section_counts(objects), density, section_scales=scales))
    report["lightmap_layout_reused"] = reusable
    report["lightmap"] = layout.summary(objects, density)
    return layout


@dataclass
class Lightmap:
    layout: Layout
    pixels: np.ndarray
    texels: int
    scale: np.ndarray | None = None
    sampling: dict | None = None

    @property
    def needs_resampling(self):
        return self.sampling is None or self.sampling["revision"] != SAMPLING_REVISION

    def summary(self, objects, density):
        result = self.layout.summary(objects, density, self.texels)
        if self.sampling is not None:
            result["sampling"] = {**self.sampling, "recoveries": [
                _locate_recovery(item, objects) for item in self.sampling["recoveries"]
            ]}
        return result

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
        header = {"size": [self.layout.width, self.layout.height], "charts": self.layout.charts,
                  "texels": self.texels, "scale": self.scale.tolist()}
        if self.sampling is not None:
            header["sampling"] = self.sampling
        return header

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
        sampling = header.get("sampling")
        if sampling is not None:
            _validate_sampling(sampling, width, height, texels, n)
        return cls(Layout(width, height, charts, uv), samples * scale, texels, scale, sampling)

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
        mapped = receivers(objects)
        if uid not in mapped:
            raise ValueError(f"--lightmap-probe: {entity!r} has Lightmap Scale 0 and receives probes only")
        start = sum(obj["triangles"] for key, obj in mapped.items() if key < uid)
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

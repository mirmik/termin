"""Versioned, deterministic sidecar for one saved source scene."""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path
import tempfile

import numpy as np

from termin.player._lighting_scene import probe_grid, union_bounds


_SKY_ONLY = b"TERMIN-LIGHTING 1\n"
_MAGIC = b"TERMIN-LIGHTING 2\n"
_HEADER_LIMIT = 16 * 1024 * 1024
_SAMPLES = {"preview": 32, "final": 256}


def lighting_path(scene_path: str | Path) -> Path:
    return Path(scene_path).with_suffix(".scene.lighting")


def settings_for(quality: str, spacing: float, bounces: int = 0) -> dict:
    if quality not in _SAMPLES:
        raise ValueError("quality must be preview or final")
    if not math.isfinite(spacing) or spacing <= 0 or not np.finfo(np.float32).tiny <= spacing <= np.finfo(np.float32).max:
        raise ValueError("--spacing must be a positive finite distance in scene units")
    if type(bounces) is not int or not 0 <= bounces <= 4:
        raise ValueError("--bounces must be an integer from 0 to 4")
    return {"quality": quality, "spacing": spacing, "samples": _SAMPLES[quality], "bounces": bounces}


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


@dataclass
class Lighting:
    scene_uuid: str
    settings: dict
    objects: dict
    grid: dict
    values: np.ndarray
    sky: tuple[float, ...] | None = None
    indirect: np.ndarray | None = None

    def __post_init__(self):
        if self.settings["bounces"] == 0:
            if self.indirect is not None or self.sky is not None:
                raise ValueError("unexpected indirect lighting for sky-only bake")
            return
        if (self.sky is None or len(self.sky) != 3 or not all(math.isfinite(x) and x >= 0 for x in self.sky)
                or not all(obj.get("surface_digest") for obj in self.objects.values())):
            raise ValueError("invalid sky or missing surface signatures for diffuse bake")
        if (self.indirect is None or self.indirect.shape != self.values.shape + (3,)
                or not np.isfinite(self.indirect).all() or self.indirect.min() < 0
                or self.indirect.max() > np.finfo(np.float16).max):
            raise ValueError("invalid indirect lighting or radiance exceeds RGB16F range")
        # Round before answering probes so the first bake and later checks agree.
        self.indirect = self.indirect.astype("<f2", copy=False).astype(np.float32)

    def write(self, path: Path) -> None:
        header = json.dumps({
            "scene_uuid": self.scene_uuid, "settings": self.settings, "objects": self.objects, "grid": self.grid,
            "sky": self.sky,
        }, sort_keys=True, separators=(",", ":"), allow_nan=False).encode("utf-8") + b"\n"
        if len(header) > _HEADER_LIMIT:
            raise ValueError("lighting metadata exceeds 16 MiB")
        checksum = hashlib.sha256(header)
        parts = [self.values]
        if self.indirect is not None:
            parts.append(self.indirect.astype("<f2"))
        for data in parts:
            checksum.update(data)
        # One rename publishes both the geometry signatures and the matching samples.
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".lighting-", delete_on_close=False) as tmp:
            tmp.write(_MAGIC)
            tmp.write(checksum.digest())
            tmp.write(header)
            for data in parts:
                tmp.write(data)
            tmp.close()
            Path(tmp.name).replace(path)

    @classmethod
    def read(cls, path: Path) -> Lighting | None:
        try:
            stream = path.open("rb")
        except FileNotFoundError:
            return None
        with stream:
            magic = stream.readline(len(_MAGIC) + 1)
            if magic not in (_MAGIC, _SKY_ONLY):
                raise ValueError(f"{path}: unsupported lighting format")
            expected = stream.read(32)
            header = stream.readline(_HEADER_LIMIT + 1)
            if len(header) > _HEADER_LIMIT or not header.endswith(b"\n"):
                raise ValueError(f"{path}: invalid lighting header size")
            payload = stream.read(4096 * 4096 * (7 if magic == _MAGIC else 1) + 1)
        checksum = hashlib.sha256(header)
        checksum.update(payload)
        if checksum.digest() != expected:
            raise ValueError(f"{path}: lighting checksum mismatch")
        try:
            info = json.loads(header)
            options = info["settings"]
            if magic == _SKY_ONLY:
                options["bounces"] = 0
            settings = settings_for(options["quality"], options["spacing"], options["bounces"])
            objects = info["objects"]
            bounds = _checked_bounds(objects)
            grid = probe_grid(bounds, settings["spacing"])
            count = grid["probes"]
            expected_size = count * (7 if settings["bounces"] else 1)
            if not info["scene_uuid"] or options != settings or grid != info["grid"] or len(payload) != expected_size:
                raise ValueError("inconsistent scene, grid or sample count")
            values = np.frombuffer(payload, dtype=np.uint8, count=count).reshape(grid["size"][::-1])
            sky, rgb = None, None
            if settings["bounces"]:
                sky = tuple(info["sky"])
                rgb = np.frombuffer(payload, dtype="<f2", offset=count).reshape((*grid["size"][::-1], 3))
            return cls(info["scene_uuid"], settings, objects, grid, values, sky, rgb)
        except (KeyError, TypeError, ValueError, AttributeError, OverflowError) as error:
            raise ValueError(f"{path}: invalid lighting data ({error})") from error

    def sample(self, position) -> dict:
        """Report trilinear sky visibility at a world-space point, as in the shader."""
        point = np.asarray(position, dtype=float)
        if point.shape != (3,) or not np.isfinite(point).all():
            raise ValueError("expected three finite coordinates for --probe")
        p = (point - self.grid["origin"]) / self.grid["spacing"]
        last = np.asarray(self.grid["size"]) - 1
        inside = bool(np.all((p >= 0) & (p <= last)))
        value = 1.0
        rgb = np.zeros(3)
        if inside:
            lo = p.astype(int)
            hi = np.minimum(lo + 1, last)
            delta = p - lo
            value = 0.0
            for bits in np.ndindex(2, 2, 2):
                x, y, z = np.where(bits, hi, lo)
                weight = np.prod(np.where(bits, delta, 1 - delta))
                value += float(weight * self.values[z, y, x] / 255)
                if self.indirect is not None:
                    rgb += weight * self.indirect[z, y, x]
        result = {"position": point.tolist(), "inside": inside, "sky_visibility": value}
        if self.indirect is not None:
            result["indirect_rgb"] = rgb.tolist()
        return result

"""Versioned, deterministic sidecar for one saved source scene."""

from __future__ import annotations

from collections.abc import Callable
import hashlib
import json
import math
import os
from pathlib import Path
import tempfile
import zlib

import numpy as np

from termin.player._lighting_probes import (
    LocalProbes, ProbeField, ProbeVolume, _BSP_LIMIT, _BSP_NODE, probe_atlas, probe_grid,
)
from termin.player._lighting_scene import union_bounds
from termin.player._lighting_lights import light_counts
from termin.player._lighting_maps import Lightmap
from termin.project_modules.runtime_scene import lighting_path as lighting_path


_SKY_ONLY = b"TERMIN-LIGHTING 1\n"
_ISOTROPIC = b"TERMIN-LIGHTING 2\n"
_DIRECTIONAL = b"TERMIN-LIGHTING 3\n"
_MAPPED_RAW = b"TERMIN-LIGHTING 4\n"
_MAPPED = b"TERMIN-LIGHTING 5\n"
_BSP = b"TERMIN-LIGHTING 6\n"
_ZONED = b"TERMIN-LIGHTING 7\n"
_HEADER_LIMIT = 16 * 1024 * 1024
_SAMPLES = {"preview": 32, "final": 256}


def _read_payload(stream, magic: bytes, path: Path) -> bytes:
    # SH packs four atlas slices per Z layer, so 25 bytes per SH probe
    # still fit within the upper bound for a single RGB atlas.
    limit = 4096 * 4096 * (1 if magic == _SKY_ONLY else 7)
    if magic in (_MAPPED_RAW, _MAPPED, _BSP, _ZONED):
        # RGBA16F texels and at most 4M triangles with float2 per corner.
        limit += 4096 * 4096 * 8 + 4194304 * 24
    if magic in (_BSP, _ZONED):
        limit += 4194304 * 4 + _BSP_LIMIT * _BSP_NODE.itemsize
    compressed = magic in (_MAPPED, _BSP, _ZONED)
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


def _decode_directional(info, payload, offset, has_bsp):
    grid = info["grid"]
    count = grid["probes"]
    last = offset + count * 25
    scale = np.asarray(info["scale"], dtype=np.float32)
    if scale.shape != (3,) or not np.isfinite(scale).all() or scale.min() < 1:
        raise ValueError("invalid SH scale")
    if len(payload) < last:
        raise ValueError("truncated directional lighting")
    shape = tuple(grid["size"][::-1])
    values = np.frombuffer(payload, dtype=np.uint8, count=count, offset=offset).reshape(shape).copy()
    sh = np.frombuffer(payload, dtype="<f2", count=count * 12, offset=offset + count).reshape(*shape, 4, 3)
    bsp = None
    if has_bsp:
        nodes = info["bsp_nodes"]
        if type(nodes) is not int or not 0 <= nodes <= _BSP_LIMIT:
            raise ValueError("invalid probe BSP node count")
        end = last + count * 4 + nodes * _BSP_NODE.itemsize
        if end > len(payload):
            raise ValueError("truncated probe BSP payload")
        bsp = payload[last:end]
        last = end
    return values, sh * scale, scale, bsp, last


def _volume_descriptors(info, magic):
    if "volumes" not in info:
        return []
    entries = info["volumes"]
    if magic != _ZONED or not isinstance(entries, list) or not entries or len(entries) > 8:
        raise ValueError("invalid number or version of local probe volumes")
    volumes = []
    for entry in entries:
        volume = ProbeVolume(entry["uuid"], entry["name"], entry["bounds"],
                             entry["grid"]["spacing"], entry["blend_distance"])
        if volume.grid != entry["grid"]:
            raise ValueError("inconsistent local grid or sample count")
        volumes.append(volume)
    return volumes


class Lighting(ProbeField):
    """The world grid plus its immutable local refinements and optional static atlas."""

    def __init__(self, scene_uuid, settings, objects, grid, values, sky=None, indirect=None, sh=None,
                 lights=None, lightmap=None, _scale=None, bsp=None, volumes=()):
        super().__init__(grid, values, indirect=indirect, sh=sh, _scale=_scale, bsp=bsp)
        self.scene_uuid = scene_uuid
        self.settings = settings
        self.objects = objects
        self.sky = sky
        self.lights = lights if lights is not None else {}
        self.lightmap = lightmap
        self.volumes = tuple(volumes)
        if self.volumes:
            order = [(p.volume.spacing, p.volume.uuid) for p in self.volumes]
            if bsp is None or order != sorted(order) or len({uid for _, uid in order}) != len(order):
                raise ValueError("expected unique local volumes in finest-first order with probe visibility")
            self._atlas()
        if ((lightmap is not None) != ("lightmap_density" in settings)
                or (lightmap is not None and sh is None)):
            raise ValueError("lightmaps require matching density and directional probes")
        if settings["bounces"] == 0:
            if indirect is not None or sky is not None or sh is not None or self.lights:
                raise ValueError("unexpected indirect lighting for sky-only bake")
            return
        if (sky is None or len(sky) != 3 or not all(math.isfinite(x) and x >= 0 for x in sky)
                or not all(obj.get("surface_digest") for obj in objects.values())):
            raise ValueError("invalid sky or missing surface signatures for diffuse bake")
        if sh is not None:
            light_counts(self.lights)
        elif self.lights or indirect is None:
            raise ValueError("invalid indirect lighting")

    def _atlas(self):
        grids = [(self.grid, self.node_count)] + [(p.field.grid, p.field.node_count) for p in self.volumes]
        return probe_atlas(grids, self.representation)

    def summary(self) -> dict:
        atlas = self._atlas()
        result = {"settings": self.settings, "grid": self.grid, "representation": self.representation,
                  "lights": light_counts(self.lights), "probe_atlas": atlas}
        if self.bsp is not None:
            result["probe_visibility"] = self.visibility_summary()
        if self.volumes:
            result["volumes"] = [dict(p.volume.metadata(), probe_visibility=p.field.visibility_summary())
                                 for p in self.volumes]
        # Native sample arrays and per-corner UVs. No Python scratch data,
        # mesh copies, allocator overhead or device-specific alignment.
        cpu = atlas["probes"] * {"sky": 1, "rgb": 13, "sh1": 49}[self.representation]
        if self.bsp is not None:
            cpu += len(self.bsp) + sum(len(p.field.bsp) for p in self.volumes)
        gpu = atlas["gpu_bytes"]
        if self.lightmap is not None:
            result["lightmap"] = self.lightmap.summary(self.objects, self.settings["lightmap_density"])
            cpu += self.lightmap.layout.uv.nbytes + self.lightmap.pixels.size * 4
            gpu += self.lightmap.pixels.size * 2
        result["storage"] = {"cpu_array_bytes": cpu, "gpu_texture_bytes": gpu, "staging_bytes": gpu}
        return result

    def sample(self, position, normals=()) -> dict:
        if not self.volumes:
            return self.sample_grid(position, normals)
        point = np.asarray(position, dtype=float)
        if point.shape != (3,) or not np.isfinite(point).all():
            raise ValueError("expected three finite coordinates for --probe")
        normals = tuple(normals)
        remaining = 1.0
        parts = []
        for local in self.volumes:
            w = local.volume.weight(point)
            if w > 0:
                parts.append((local.volume.uuid, remaining * w, local.field.sample_grid(point, normals)))
                remaining *= 1 - w
                if remaining <= 0:
                    break
        if remaining > 0:
            parts.append((None, remaining, self.sample_grid(point, normals)))

        def blend(key, index=None):
            mixed = sum(w * np.asarray((sample if index is None else sample["directions"][index])[key])
                        for _, w, sample in parts)
            return mixed.tolist()

        result = {"position": point.tolist(), "inside": any(sample["inside"] for _, _, sample in parts),
                  "sky_visibility": blend("sky_visibility"), "indirect_rgb": blend("indirect_rgb"),
                  "weights": [{"uuid": uid, "weight": weight} for uid, weight, _ in parts]}
        if normals:
            result["directions"] = [
                {"normal": direction["normal"], "diffuse_rgb": blend("diffuse_rgb", i),
                 "surface_rgb": blend("surface_rgb", i), "surface_sky_visibility": blend("surface_sky_visibility", i)}
                for i, direction in enumerate(parts[0][2]["directions"])
            ]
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
        if self.volumes:
            info["volumes"] = [dict(p.volume.metadata(), scale=p.field._scale.tolist(), bsp_nodes=p.field.node_count)
                               for p in self.volumes]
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
        for local in self.volumes:
            parts.extend((local.field.values, local.field._pack_sh(), local.field.bsp))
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
                magic = _ZONED if self.volumes or any("lightmap_scale" in obj for obj in self.objects.values()) else _BSP
            tmp.write(magic)
            tmp.write(checksum.digest())
            tmp.write(header)
            if magic not in (_MAPPED, _BSP, _ZONED):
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
            if magic not in (_ZONED, _BSP, _MAPPED, _MAPPED_RAW, _DIRECTIONAL, _ISOTROPIC, _SKY_ONLY):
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
            has_bsp = magic in (_BSP, _ZONED)
            mapped = magic in (_MAPPED_RAW, _MAPPED) or (has_bsp and "lightmap" in info)
            directional = mapped or magic == _DIRECTIONAL or has_bsp
            if (not mapped or magic != _ZONED) and any("lightmap_scale" in obj for obj in objects.values()):
                raise ValueError("receiver scales require a version 7 lightmap")
            grid = probe_grid(bounds, settings["spacing"], directional=directional)
            if not info["scene_uuid"] or options != settings or grid != info["grid"]:
                raise ValueError("inconsistent scene, grid or sample count")
            descriptors = _volume_descriptors(info, magic)
            if directional:
                values, sh, scale, bsp, offset = _decode_directional(info, payload, 0, has_bsp)
                volumes = []
                for volume, entry in zip(descriptors, info.get("volumes", ()), strict=True):
                    local, coeffs, factors, tree, offset = _decode_directional(entry, payload, offset, True)
                    field = ProbeField(volume.grid, local, sh=coeffs, _scale=factors, bsp=tree)
                    volumes.append(LocalProbes(volume, field))
                lightmap = None
                if mapped:
                    lightmap = Lightmap.read(info["lightmap"], objects, payload, offset)
                elif len(payload) != offset:
                    raise ValueError("inconsistent lighting sample count")
                return cls(info["scene_uuid"], settings, objects, grid, values, tuple(info["sky"]),
                           sh=sh, lights=info["lights"], lightmap=lightmap, _scale=scale, bsp=bsp, volumes=volumes)
            count = grid["probes"]
            if len(payload) != count * (7 if settings["bounces"] else 1):
                raise ValueError("inconsistent lighting sample count")
            values = np.frombuffer(payload, dtype=np.uint8, count=count).reshape(grid["size"][::-1])
            sky, rgb = None, None
            if settings["bounces"]:
                sky = tuple(info["sky"])
                rgb = np.frombuffer(payload, dtype="<f2", offset=count).reshape((*grid["size"][::-1], 3))
            return cls(info["scene_uuid"], settings, objects, grid, values, sky, rgb)
        except (KeyError, TypeError, ValueError, AttributeError, OverflowError) as error:
            raise ValueError(f"{path}: invalid lighting data ({error})") from error

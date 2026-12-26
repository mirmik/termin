"""TMS1 files with packed little-endian vertices, indices and optional morph arrays."""

from __future__ import annotations

import json
import os
from pathlib import Path
import struct
from typing import Any, BinaryIO


_PREFIX = struct.Struct("<4sI")
_MAGIC = b"TMS1"
_UINT32_MAX = (1 << 32) - 1


def _integer(value: object, minimum: int, maximum: int) -> bool:
    return type(value) is int and minimum <= value <= maximum


def _validate_header(spec: dict[str, Any]) -> None:
    if not isinstance(spec, dict) or "vertices" in spec or "indices" in spec:
        raise ValueError("invalid mesh metadata")
    for key in ("uuid", "name"):
        if not isinstance(spec.get(key), str) or not spec[key] or "\0" in spec[key]:
            raise ValueError(f"invalid mesh {key}")
    if len(spec["uuid"].encode()) >= 64:
        raise ValueError("mesh uuid exceeds registry capacity")
    for key in ("vertex_count", "index_count", "stride"):
        if not _integer(spec.get(key), 1, _UINT32_MAX):
            raise ValueError(f"invalid mesh {key}")
    if not _integer(spec.get("morph_target_count", 0), 0, _UINT32_MAX):
        raise ValueError("invalid morph target count")
    # Match the fixed-size vertex layout in tgfx_types.h.
    layout = spec.get("layout")
    if not isinstance(layout, list) or not 1 <= len(layout) <= 8:
        raise ValueError("invalid mesh layout")
    stride = 0
    for attr in layout:
        if (
            not isinstance(attr, dict)
            or attr.get("type") != "float32"
            or not isinstance(attr.get("name"), str)
            or not 0 < len(attr["name"].encode()) < 32
            or "\0" in attr["name"]
            or not _integer(attr.get("location"), 0, 255)
            or not _integer(attr.get("components"), 1, 4)
        ):
            raise ValueError("unsupported vertex attribute")
        stride += 4 * attr["components"]
    if stride != spec["stride"]:
        raise ValueError("mesh stride does not match layout")
    if not isinstance(spec.get("use_shader_input_locations", False), bool):
        raise ValueError("invalid mesh use_shader_input_locations")
    if spec.get("draw_mode") not in ("triangles", "lines") or not isinstance(spec.get("submeshes"), list):
        raise ValueError("invalid mesh draw mode or submeshes")
    for part in spec["submeshes"]:
        if (
            not isinstance(part, dict)
            or not _integer(part.get("first_index"), 0, spec["index_count"] - 1)
            or not _integer(part.get("index_count"), 1, spec["index_count"] - part["first_index"])
            or not _integer(part.get("vertex_offset", 0), -(1 << 31), (1 << 31) - 1)
            or not _integer(part.get("material_slot", 0), 0, _UINT32_MAX)
            or part.get("draw_mode") not in ("triangles", "lines")
        ):
            raise ValueError("invalid submesh metadata")


def write_mesh(path: Path, spec: dict[str, Any]) -> None:
    import numpy as np

    header = spec.copy()
    vertices = np.ascontiguousarray(header.pop("vertices"), dtype="<f4")
    indices = np.ascontiguousarray(header.pop("indices"), dtype="<u4").reshape(-1)
    header["index_count"] = indices.size
    morphs = []
    count = header.get("morph_target_count", 0)
    if count:
        for key in ("morph_weights", "morph_positions", "morph_normals"):
            shape = (count,) if key == "morph_weights" else (count, header["vertex_count"], 3)
            array = np.ascontiguousarray(header.pop(key, None), dtype="<f4")
            if array.shape != shape or not np.isfinite(array).all():
                raise ValueError(f"invalid mesh {key}")
            morphs.append(array)
    _validate_header(header)
    if vertices.nbytes != header["stride"] * header["vertex_count"]:
        raise ValueError("mesh vertex buffer does not match layout and vertex count")
    for part in header["submeshes"] or [{"first_index": 0, "index_count": indices.size}]:
        start = part["first_index"]
        section = indices[start:start + part["index_count"]]
        offset = part.get("vertex_offset", 0)
        if int(section.min()) + offset < 0 or int(section.max()) + offset >= header["vertex_count"]:
            raise ValueError("out-of-range vertex index")
    metadata = json.dumps(header, ensure_ascii=False, separators=(",", ":"), allow_nan=False).encode()
    with path.open("wb") as stream:
        stream.write(_PREFIX.pack(_MAGIC, len(metadata)))
        stream.write(metadata)
        stream.write(vertices)
        stream.write(indices)
        for array in morphs:
            stream.write(array)


def read_mesh_header(stream: BinaryIO) -> dict[str, Any]:
    """Validate metadata and file length without loading the geometry. Leave the cursor at the first vertex."""
    size = os.fstat(stream.fileno()).st_size
    prefix = stream.read(_PREFIX.size)
    if len(prefix) != _PREFIX.size:
        raise ValueError("truncated mesh header")
    magic, length = _PREFIX.unpack(prefix)
    if magic != _MAGIC:
        raise ValueError("unsupported mesh format or version")
    if length > size - _PREFIX.size:
        raise ValueError("truncated mesh metadata")
    header = json.loads(stream.read(length).decode())
    _validate_header(header)
    base_size = header["stride"] * header["vertex_count"] + 4 * header["index_count"]
    morph_size = header.get("morph_target_count", 0) * (4 + 24 * header["vertex_count"])
    if size - stream.tell() != base_size + morph_size:
        raise ValueError("mesh payload size does not match metadata")
    return header

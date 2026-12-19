"""Wire format and bounds of packed probe visibility trees."""

import hashlib
import json
import struct
import zlib

import numpy as np
import pytest

from termin.player._lighting_artifact import Lighting, settings_for
from termin.player._lighting_maps import Layout, Lightmap
from termin.player._lighting_probes import probe_grid


_MAGIC = b"TERMIN-LIGHTING 6\n"
_BOUNDS = {"min": [0, 0, 0], "max": [2, 1, 1]}
_GRID = probe_grid(_BOUNDS, 1, directional=True)
_SHAPE = tuple(_GRID["size"][::-1])


def _tree(depth):
    roots = np.full(_SHAPE, 255, dtype="<u4")
    roots[1, 2, 3] = 255 + depth if depth else 0x55
    nodes = [struct.pack("<4fII", 1, 0, 0, -0.5, 255 + i if i else 0x55, 0xAA) for i in range(depth)]
    return roots.tobytes() + b"".join(nodes)


def _lighting(bsp, mapped=False, directional=True):
    obj = {"name": "Floor", "digest": "a", "surface_digest": "b", "bounds": _BOUNDS}
    lightmap = None
    if mapped:
        obj.update(triangles=1, sections=[[0, 0, 1]])
        uv = np.array([[[0, 0], [1, 0], [0, 1]]], dtype=np.float32)
        lightmap = Lightmap(Layout(1, 1, 1, uv), np.array([[[0.5, 2, 3, 4]]], dtype=np.float32), 1)
    values = np.arange(_GRID["probes"], dtype=np.uint8).reshape(_SHAPE)
    sh = np.ones((*_SHAPE, 4, 3), dtype=np.float32) if directional else None
    return Lighting("test", settings_for("preview", 1, 1, 2 if mapped else 0), {"floor": obj},
                    _GRID, values, (0, 0, 0), sh=sh, lightmap=lightmap, bsp=bsp)


@pytest.mark.parametrize("mapped", [False, True])
@pytest.mark.parametrize("depth", [0, 1, 16])
def test_probe_bsp_roundtrip(tmp_path, mapped, depth):
    path = tmp_path / "test.scene.lighting"
    bsp = _tree(depth)
    lighting = _lighting(bsp, mapped)
    lighting.write(path)
    saved = path.read_bytes()
    assert saved.startswith(_MAGIC)
    header, data = saved[len(_MAGIC) + 32:].split(b"\n", 1)
    info = json.loads(header)
    assert info["bsp_nodes"] == depth
    assert ("lightmap" in info) == mapped
    payload = zlib.decompress(data)
    assert saved[len(_MAGIC):len(_MAGIC) + 32] == hashlib.sha256(header + b"\n" + payload).digest()
    start = _GRID["probes"] * 25
    assert payload[start:start + len(bsp)] == bsp

    restored = Lighting.read(path)
    np.testing.assert_array_equal(restored.values, lighting.values)
    np.testing.assert_array_equal(restored.sh, lighting.sh)
    assert restored.bsp == bsp
    assert restored._roots.shape == _SHAPE
    assert restored._roots[1, 2, 3] == (255 + depth if depth else 0x55)
    assert len(restored._nodes) == depth
    if depth:
        np.testing.assert_array_equal(restored._nodes[0]["plane"], [1, 0, 0, -0.5])
        assert restored._nodes[0]["negative"] == 0x55
        assert restored._nodes[0]["positive"] == 0xAA
    if mapped:
        np.testing.assert_array_equal(restored.lightmap.layout.uv, lighting.lightmap.layout.uv)
        np.testing.assert_array_equal(restored.lightmap.pixels, lighting.lightmap.pixels)
    restored.write(path)
    assert path.read_bytes() == saved


@pytest.mark.parametrize("mapped", [False, True])
def test_no_bsp_keeps_previous_format(tmp_path, mapped):
    path = tmp_path / "test.scene.lighting"
    _lighting(None, mapped).write(path)
    assert path.read_bytes().startswith(b"TERMIN-LIGHTING 5\n" if mapped else b"TERMIN-LIGHTING 3\n")
    restored = Lighting.read(path)
    assert restored.bsp is restored._roots is restored._nodes is None


def test_invalid_bsp_bake():
    with pytest.raises(ValueError, match="directional"):
        _lighting(_tree(1), directional=False)
    with pytest.raises(ValueError, match="size"):
        _lighting(_tree(1)[:-1])


@pytest.mark.parametrize(("offset", "value", "error"), [
    (0, 257, "root reference"),
    (4 * (_SHAPE[-1] - 1), 0, "boundary padding"),
    (-24, 0x7F800000, "plane"),
    (-12, 0x7FC00000, "plane"),
    (-8, 256, "child reference"),
    (-4, 0xFFFFFFFF, "child reference"),
])
def test_invalid_bsp_records(tmp_path, offset, value, error):
    bsp = bytearray(_tree(1))
    struct.pack_into("<I", bsp, offset, value)
    _reject(tmp_path, 1, bsp, error)


@pytest.mark.parametrize("count", [-1, True, 1.0, 4194049, None])
def test_invalid_bsp_count(tmp_path, count):
    _reject(tmp_path, count, _tree(1), "node count")


def test_bsp_depth_and_extent(tmp_path):
    _reject(tmp_path, 17, _tree(17), "maximum depth")
    _reject(tmp_path, 1, _tree(1)[:-1], "truncated")
    _reject(tmp_path, 1, _tree(1) + b"x", "sample count")


def _reject(tmp_path, count, bsp, error):
    # Recompute the digest so malformed records reach the structural checks.
    path = tmp_path / "test.scene.lighting"
    _lighting(_tree(1)).write(path)
    header, data = path.read_bytes()[len(_MAGIC) + 32:].split(b"\n", 1)
    info = json.loads(header)
    info["bsp_nodes"] = count
    header = json.dumps(info).encode() + b"\n"
    payload = zlib.decompress(data)[:_GRID["probes"] * 25] + bsp
    path.write_bytes(_MAGIC + hashlib.sha256(header + payload).digest() + header + zlib.compress(payload))
    with pytest.raises(ValueError, match=error):
        Lighting.read(path)

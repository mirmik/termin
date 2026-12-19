"""Shared probe atlas, deterministic file layout and continuous multi-grid sampling."""

import hashlib
import json
import zlib

import numpy as np
import pytest

from termin.player._lighting_artifact import Lighting, settings_for
from termin.player._lighting_probes import LocalProbes, ProbeField, ProbeVolume, probe_grid
from termin.render import BakedLighting


_MAGIC = b"TERMIN-LIGHTING 7\n"
_BOX = {"min": [-1, -1, -1], "max": [1, 1, 1]}


def _samples(grid, value, sky, mask=255):
    shape = tuple(grid["size"][::-1])
    sh = np.zeros((*shape, 4, 3), np.float32)
    sh[..., 0, :] = value
    sh[..., 1, 2] = -1
    roots = np.full(shape, 255, dtype="<u4")
    roots[:-1, :-1, :-1] = mask
    return dict(values=np.full(shape, sky, dtype=np.uint8), sh=sh, bsp=roots.tobytes())


def _local(uid, spacing, value, sky, mask=255):
    volume = ProbeVolume(uid, uid, _BOX, spacing, 1.0)
    return LocalProbes(volume, ProbeField(volume.grid, **_samples(volume.grid, value, sky, mask)))


def _lighting(*volumes):
    base = probe_grid(_BOX, 2, directional=True)
    obj = {"floor": {"name": "Floor", "digest": "a", "surface_digest": "b", "bounds": _BOX}}
    return Lighting("test", settings_for("preview", 2, 1), obj, base, sky=(1, 1, 1),
                    **_samples(base, [0, 0.25, 2], 0), volumes=volumes)


def test_fade_is_continuous_across_a_door_and_composes_visible_light():
    fine = _local("fine", 0.25, [2, 0, 0], 255)
    data = _lighting(fine)
    # A translated receiver, sampled at the interior, transition and exterior.
    for x in np.linspace(0.9, 2.1, 121):
        result = data.sample([x, 0, 0], [(1, 0, 0)])
        direction = result["directions"][0]
        t = np.clip(x - 1, 0, 1)
        world = t * t * (3 - 2 * t)
        expected = [2 * (1 - world), world * 0.25, world]
        np.testing.assert_allclose(direction["surface_rgb"], expected, atol=1e-6)
        np.testing.assert_allclose(direction["diffuse_rgb"], expected, atol=1e-6)
        assert direction["surface_sky_visibility"] == pytest.approx(1 - world)
        assert sum(part["weight"] for part in result["weights"]) == pytest.approx(1)
    # Local BSP sees no corner. Blending must not reintroduce a full-strength
    # exterior or evaluate SH after accidentally merging the two masks.
    masked = _lighting(_local("dark", 0.25, [2, 0, 0], 255, mask=0))
    point = masked.sample([1.5, 0, 0], [(1, 0, 0)])
    assert point["directions"][0]["surface_rgb"] == pytest.approx([0, 0.125, 0.5])
    assert point["directions"][0]["surface_sky_visibility"] == 0


def test_overlapping_grids_round_trip_keep_independent_scales_and_priority(tmp_path):
    small = _local("a", 0.25, [131072, 1, 0], 255)
    large = _local("b", 0.5, [0.125, 2, 1], 127)
    data = _lighting(small, large)
    assert data.sample([1.5, 0, 0])["weights"] == [
        {"uuid": "a", "weight": 0.5}, {"uuid": "b", "weight": 0.25}, {"uuid": None, "weight": 0.25}]
    assert data.sample([0, 0, 0])["indirect_rgb"] == [131072, 1, 0]
    with pytest.raises(ValueError, match="finest-first"):
        _lighting(large, small)
    with pytest.raises(ValueError, match="unique"):
        _lighting(small, small)
    path = tmp_path / "local.scene.lighting"
    data.write(path)
    original = path.read_bytes()
    assert original.startswith(_MAGIC)
    read = Lighting.read(path)
    assert read.summary() == data.summary()
    assert read.sample([1.75, 0, 0], [(1, 0, 0)]) == data.sample([1.75, 0, 0], [(1, 0, 0)])
    assert BakedLighting.load(path).probe_volume_count == 2
    read.write(path)
    assert path.read_bytes() == original
    header, packed = original[len(_MAGIC) + 32:].split(b"\n", 1)
    # Test the format checks even with a valid payload checksum.
    for which in ("bounds", "size", "trailing", "truncated", "count", "order"):
        info = json.loads(header)
        payload = zlib.decompress(packed)
        if which == "bounds":
            info["volumes"][0]["bounds"]["max"][2] = 100
        elif which == "size":
            info["volumes"][1]["grid"]["probes"] = 0
        elif which == "trailing":
            payload += b"!"
        elif which == "truncated":
            payload = payload[:-1]
        elif which == "count":
            info["volumes"] *= 5
        else:
            info["volumes"].reverse()
        line = json.dumps(info).encode() + b"\n"
        path.write_bytes(_MAGIC + hashlib.sha256(line + payload).digest() + line + zlib.compress(payload))
        with pytest.raises(ValueError):
            Lighting.read(path)
        with pytest.raises(ValueError):
            BakedLighting.load(path)


def test_shared_atlas_checks_the_combined_budget_and_the_extra_node_rows():
    fits = (2048, 2048, 2, 0)
    assert list(BakedLighting.probe_atlas_size([fits, fits])) == [4096, 4096]
    with pytest.raises(ValueError, match="combined"):
        BakedLighting.probe_atlas_size([fits, (2048, 2048, 2, 1)])
    with pytest.raises(ValueError, match="maximum"):
        BakedLighting.probe_atlas_size([(1, 1, 4, 0)] * 10)
    for spacing, fade in [(0, 1), (0.25, 0), (-1, 1), (float("nan"), 1), (1, float("inf"))]:
        with pytest.raises(ValueError, match="positive"):
            ProbeVolume("x", "Room", _BOX, spacing, fade)


def test_volume_must_still_have_extent_when_loaded_into_the_gpu():
    # The grid spacing is representable here, but the two X faces round to the same float.
    bounds = {"min": [999999.99, 0, 0], "max": [1000000.01, 1, 1]}
    with pytest.raises(ValueError, match="Room: .*bounds.*float32"):
        ProbeVolume("x", "Room", bounds, 0.25, 0.25)
    bounds["max"][0] = 1000000.25
    assert ProbeVolume("x", "Room", bounds, 0.25, 0.25).grid["spacing"] == 0.25

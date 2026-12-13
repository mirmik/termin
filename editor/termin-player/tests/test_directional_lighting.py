"""Directional sidecars can be read and sampled on CPU, without an editor or renderer."""

import numpy as np
import pytest

from termin.player._lighting_artifact import Lighting, settings_for
from termin.player._lighting_scene import probe_grid


def _inputs():
    bounds = {"min": [0, 0, 0], "max": [1, 1, 1]}
    grid = probe_grid(bounds, 1, directional=True)
    obj = {"floor": {"name": "Floor", "digest": "a", "surface_digest": "b", "bounds": bounds}}
    return "test", settings_for("preview", 1, 1), obj, grid, np.zeros((4, 4, 4), dtype=np.uint8), (0, 0, 0)


def test_signed_hdr_roundtrip_and_interpolation_before_clamping(tmp_path):
    path = tmp_path / "demo.scene.lighting"
    sh = np.zeros((4, 4, 4, 4, 3), dtype=np.float32)
    sh[..., 0, :] = [65536, 0.125, 1]
    sh[..., 1, :] = [-98304, 0.25, 0]
    sh[:, :, 2, 1, :] *= -1
    sh[..., 3, 2] = 0.5
    lighting = Lighting(*_inputs(), sh=sh)
    lighting.write(path)
    original = path.read_bytes()
    assert original.startswith(b"TERMIN-LIGHTING 3\n")
    read = Lighting.read(path)
    np.testing.assert_array_equal(read.sh, sh)
    point = read.sample([0, 0, 0], [(4, 0, 0), (0, 0, -1)])
    assert point["indirect_rgb"] == [65536, 0.125, 1]
    assert point["directions"][0]["diffuse_rgb"] == [0, 0.375, 1]
    assert point["directions"][0]["surface_rgb"] == [65536, 0.125, 1]
    assert point["directions"][1]["diffuse_rgb"] == [65536, 0.125, 0.5]
    mid = read.sample([0.5, 0, 0], [(1, 0, 0)])
    assert mid["directions"][0]["diffuse_rgb"] == point["indirect_rgb"]
    assert read.sample([3, 0, 0], [(1, 0, 0)])["directions"][0]["diffuse_rgb"] == [0, 0, 0]
    assert read.sample([2.1, 0, 0], [(-1, 0, 0)])["directions"][0]["surface_rgb"] == [0, 0, 0]
    read.write(path)
    assert path.read_bytes() == original
    path.write_bytes(original[:-1])
    with pytest.raises(ValueError, match="checksum"):
        Lighting.read(path)


def test_old_rgb_field_is_isotropic(tmp_path):
    path = tmp_path / "legacy.scene.lighting"
    rgb = np.ones((4, 4, 4, 3), dtype=np.float32)
    lighting = Lighting(*_inputs(), indirect=rgb)
    lighting.write(path)
    assert path.read_bytes().startswith(b"TERMIN-LIGHTING 2\n")
    read = Lighting.read(path)
    assert read.representation == "rgb" and not read.lights
    sample = read.sample([1, 1, 1], [(1, 0, 0), (-1, 0, 0)])
    for direction in sample["directions"]:
        assert direction["diffuse_rgb"] == sample["indirect_rgb"] == [1, 1, 1]
        assert direction["surface_rgb"] == direction["diffuse_rgb"]


def test_directional_grid_accounts_for_four_layers():
    bounds = {"min": [0, 0, 0], "max": [200, 200, 200]}
    assert probe_grid(bounds, 1)["probes"] == 203**3
    with pytest.raises(ValueError, match="Increase --spacing"):
        probe_grid(bounds, 1, directional=True)

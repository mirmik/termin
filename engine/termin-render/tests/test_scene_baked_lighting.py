import gc
import hashlib
import json
import struct
import zlib

import numpy as np
import pytest

import termin.bootstrap
import termin.mesh
from termin.render import BakedLighting, scene_render_state
from termin.scene import TcScene


@pytest.fixture
def baked_scene():
    termin.bootstrap.bootstrap_player()
    scene = TcScene.create("baked-lighting")
    try:
        yield scene
    finally:
        scene.destroy()
        termin.bootstrap.shutdown_player()


@pytest.fixture
def render_state(baked_scene):
    return scene_render_state(baked_scene)


def _write_sidecar(path, version):
    """Use the authoring writer and convert its output to the two retired encodings."""
    from termin.player._lighting_artifact import Lighting, settings_for
    from termin.player._lighting_maps import Layout, Lightmap
    from termin.player._lighting_probes import probe_grid

    bounds = {"min": [0, 0, 0], "max": [2, 2, 0]}
    objects = {"receiver": {
        "name": "Receiver", "digest": "static", "bounds": bounds,
        "surface_digest": "surface", "triangles": 1, "sections": [[0, 0, 1]],
    }}
    grid = probe_grid(bounds, 1.0, directional=version >= 3)
    # Odd probe count deliberately leaves the on-disk half floats unaligned.
    values = np.full(grid["size"][::-1], 127, np.uint8)
    settings = settings_for("preview", 1.0, int(version >= 2), 1.0 if version >= 4 else 0)
    options = {}
    if version >= 2:
        options["sky"] = (1, 1, 1)
    if version == 2:
        options["indirect"] = np.ones((*values.shape, 3), np.float32)
    if version >= 3:
        sh = np.ones((*values.shape, 4, 3), np.float32)
        sh[..., 1, :] = (-100000, 0, 1)
        options["sh"] = sh
    if version >= 4:
        layout = Layout(1, 1, 1, np.array([[[0, 0], [1, 0], [0, 1]]], np.float32))
        options["lightmap"] = Lightmap(layout, np.array([[[0.5, 1, 2, 100000]]], np.float32), 1)
    Lighting("baked-scene", settings, objects, grid, values, **options).write(path)
    if version in (1, 4):
        _, body = path.read_bytes().split(b"\n", 1)
        header, payload = body[32:].split(b"\n", 1)
        if version == 1:
            info = json.loads(header)
            del info["settings"]["bounces"], info["sky"]
            header = json.dumps(info).encode()
        else:
            payload = zlib.decompress(payload)
        content = header + b"\n" + payload
        path.write_bytes(f"TERMIN-LIGHTING {version}\n".encode() + hashlib.sha256(content).digest() + content)


def _identity(lighting):
    return lighting.index, lighting.generation


def test_native_reader_supports_all_sidecar_versions_and_retains_scene_selection(render_state, tmp_path):
    path = tmp_path / "Свет сцены.lighting"
    assert BakedLighting.load(path) is None
    assert render_state.baked_lighting is None
    _write_sidecar(path, 1)
    first = BakedLighting.load(path)
    assert first.is_valid and first.version == 1
    render_state.set_baked_lighting(first)
    assert render_state.has_sky_visibility and not render_state.has_indirect_lighting
    assert _identity(BakedLighting.load(str(path))) == _identity(first)
    assert first.version == 1
    for version in (2, 3, 4, 5):
        _write_sidecar(path, version)
        updated = BakedLighting.load(path)
        assert _identity(updated) == _identity(first)
        assert first.version == updated.version == version
        assert render_state.has_indirect_lighting == (version > 2)
        assert render_state.has_directional_lighting == (version > 3)
        assert render_state.has_lightmaps == (version > 4)
        render_state.set_baked_lighting(updated)
        assert render_state.has_indirect_lighting
        assert render_state.has_directional_lighting == (version >= 3)
        assert render_state.has_lightmaps == (version >= 4)

    identity = _identity(first)
    del first, updated
    gc.collect()
    assert _identity(render_state.baked_lighting) == identity
    render_state.clear_sky_visibility()
    gc.collect()
    # Loading a file adopts a single reference. No extra owner may keep the
    # old generation alive after the last Python owner and scene let go.
    assert _identity(BakedLighting.load(path)) != identity


def test_scene_getter_retains_manual_lighting_across_detach_and_scene_destruction(render_state):
    sky = np.ones((1, 1, 1), dtype=np.uint8)
    render_state.set_sky_visibility((0, 0, 0), 1.0, sky, sh=np.ones((*sky.shape, 4, 3), np.float32))
    owner = render_state.baked_lighting
    assert owner.is_valid
    other = TcScene.create("shared-baked-lighting")
    try:
        other_state = scene_render_state(other)
        other_state.set_baked_lighting(owner)
        render_state.set_sky_visibility((0, 0, 0), 1.0, sky)
        assert not render_state.has_directional_lighting and other_state.has_directional_lighting
        assert _identity(render_state.baked_lighting) != _identity(owner)
        assert _identity(other_state.baked_lighting) == _identity(owner)
    finally:
        other.destroy()
    assert owner.is_valid
    render_state.set_baked_lighting(owner)
    del owner
    gc.collect()
    assert render_state.has_directional_lighting
    render_state.clear_sky_visibility()
    assert render_state.baked_lighting is None


def test_native_reader_rejects_bad_files_without_replacing_live_data(render_state, tmp_path):
    path = tmp_path / "test.lighting"
    _write_sidecar(path, 5)
    held = BakedLighting.load(path)
    render_state.set_baked_lighting(held)
    valid = path.read_bytes()
    magic = b"TERMIN-LIGHTING 5\n"
    header, encoded = valid[len(magic) + 32:].split(b"\n", 1)
    payload = zlib.decompress(encoded)

    def reject(data):
        path.write_bytes(data)
        with pytest.raises(ValueError, match="baked lighting"):
            BakedLighting.load(path)
        assert held.version == 1 and render_state.has_lightmaps

    def repack(info, raw=payload):
        description = json.dumps(info).encode() + b"\n"
        return magic + hashlib.sha256(description + raw).digest() + description + zlib.compress(raw)

    reject(valid.replace(magic, b"TERMIN-LIGHTING 6\n", 1))
    reject(magic + bytes(32) + header + b"\n" + encoded)
    reject(valid[:-1])
    reject(valid + b"trailing")
    # Valid checksums keep the following structural tests independent of SHA validation.
    reject(repack(json.loads(header), payload[:-1]))
    reject(repack(json.loads(header), payload + b"extra"))
    for section, key, invalid in (
        ("grid", "spacing", 0), ("grid", "size", [4097, 5, 3]),
        ("lightmap", "size", [4097, 1]), ("lightmap", "scale", [2, 1, 1, 1]),
    ):
        info = json.loads(header)
        info[section][key] = invalid
        reject(repack(info))
    # One triangle (six float32 UVs) and one RGBA16F texel end this payload.
    reject(repack(json.loads(header), payload[:-32] + struct.pack("<f", 1.5) + payload[-28:]))
    reject(repack(json.loads(header), payload[:-8] + struct.pack("<e", -1) + payload[-6:]))
    path.unlink()
    assert BakedLighting.load(path) is None and held.is_valid
    assert render_state.has_lightmaps


def test_scene_installs_lightmaps_without_live_receivers_or_meshes(render_state):
    a, b = "left", "right"
    sky = np.ones((1, 1, 1), dtype=np.uint8)
    sh = np.ones((*sky.shape, 4, 3), dtype=np.float32)
    pixels = np.array([[[0.25, 1, 2, 3], [1, 0.1, 0, 100000]]], dtype=np.float32)
    uv = np.array([[0, 0], [0.5, 0], [0, 1]], dtype=np.float32)
    uv.flags.writeable = False
    pixels.flags.writeable = False
    bindings = [(a, uv), (b, uv + np.array([0.5, 0], dtype=np.float32))]
    args = ((0, 0, 0), 0.5, sky)
    count = termin.mesh.tc_mesh_count()
    assert not render_state.has_lightmaps
    render_state.set_sky_visibility(*args, sh=sh, lightmap=pixels, lightmap_bindings=bindings)
    assert render_state.has_lightmaps and render_state.has_directional_lighting
    assert termin.mesh.tc_mesh_count() == count
    for bad in (pixels.astype(np.float64), pixels[:, ::-1]):
        with pytest.raises(TypeError):
            render_state.set_sky_visibility(*args, sh=sh, lightmap=bad, lightmap_bindings=bindings)
    for bad in (uv.astype(np.float64), uv[::-1]):
        with pytest.raises(TypeError):
            render_state.set_sky_visibility(*args, sh=sh, lightmap=pixels, lightmap_bindings=[(a, bad)])
    for bad in (np.zeros((2, 2, 3), np.float32), np.zeros((1, 4097, 4), np.float32)):
        with pytest.raises(ValueError, match="lightmap"):
            render_state.set_sky_visibility(*args, sh=sh, lightmap=bad, lightmap_bindings=bindings)
    for channel, invalid in ((0, 1.1), (0, -0.5), (1, np.inf), (2, -1), (3, np.nan)):
        bad = pixels.copy()
        bad[0, 0, channel] = invalid
        with pytest.raises(ValueError, match="lightmap"):
            render_state.set_sky_visibility(*args, sh=sh, lightmap=bad, lightmap_bindings=bindings)
    for bad in (uv[:2], np.zeros((3, 3), np.float32), uv - 1, uv + 1, uv * np.nan):
        with pytest.raises(ValueError, match="lightmap"):
            render_state.set_sky_visibility(
                *args, sh=sh, lightmap=pixels, lightmap_bindings=[bindings[0], (b, bad)]
            )
    for bad in ([], None, [bindings[0], bindings[0]], [("", uv)], [("a\0b", uv)]):
        with pytest.raises(ValueError, match="lightmap"):
            render_state.set_sky_visibility(*args, sh=sh, lightmap=pixels, lightmap_bindings=bad)
    with pytest.raises(ValueError, match="lightmap"):
        render_state.set_sky_visibility(*args, lightmap=pixels, lightmap_bindings=bindings)
    with pytest.raises(ValueError, match="lightmap"):
        render_state.set_sky_visibility(*args, sh=sh, lightmap_bindings=bindings)
    assert render_state.has_lightmaps and render_state.has_directional_lighting
    assert termin.mesh.tc_mesh_count() == count
    render_state.set_sky_visibility(*args, sh=sh)
    assert render_state.has_directional_lighting and not render_state.has_lightmaps
    assert termin.mesh.tc_mesh_count() == count
    render_state.set_sky_visibility(*args, sh=sh, lightmap=pixels, lightmap_bindings=bindings)
    render_state.clear_sky_visibility()
    assert not render_state.has_sky_visibility and not render_state.has_lightmaps
    assert termin.mesh.tc_mesh_count() == count


def test_scene_replaces_sky_and_optional_linear_indirect_light(render_state):
    sky = np.zeros((2, 3, 4), dtype=np.uint8)
    indirect = np.full((*sky.shape, 3), 2.5, dtype=np.float32)
    sky.flags.writeable = False
    indirect.flags.writeable = False
    assert not render_state.has_sky_visibility
    assert not render_state.has_indirect_lighting
    render_state.set_sky_visibility((0, 0, 0), 0.5, sky)
    assert render_state.has_sky_visibility
    assert not render_state.has_indirect_lighting
    render_state.set_sky_visibility((0, 0, 0), 0.5, sky, indirect=indirect)
    assert render_state.has_indirect_lighting
    render_state.set_sky_visibility((0, 0, 0), 0.5, sky, None)
    assert render_state.has_sky_visibility
    assert not render_state.has_indirect_lighting
    render_state.set_sky_visibility((0, 0, 0), 0.5, sky, indirect)
    render_state.clear_sky_visibility()
    assert not render_state.has_sky_visibility
    assert not render_state.has_indirect_lighting


def test_scene_rejects_invalid_indirect_light_without_replacing_the_grid(render_state):
    sky = np.zeros((2, 3, 4), dtype=np.uint8)
    indirect = np.ones((*sky.shape, 3), dtype=np.float32)
    render_state.set_sky_visibility((0, 0, 0), 1.0, sky, indirect)
    for bad in (indirect.astype(np.float64), indirect[:, :, ::-1], indirect[..., 0]):
        with pytest.raises(TypeError):
            render_state.set_sky_visibility((0, 0, 0), 1.0, sky, bad)
    for shape in ((2, 3, 4, 4), (4, 3, 2, 3), (2, 2, 4, 3)):
        with pytest.raises(ValueError, match="match"):
            render_state.set_sky_visibility((0, 0, 0), 1.0, sky, np.ones(shape, dtype=np.float32))
    for invalid in (-0.1, np.inf, np.nan):
        indirect[-1, -1, -1, 2] = invalid
        with pytest.raises(ValueError, match="non-negative"):
            render_state.set_sky_visibility((0, 0, 0), 1.0, sky, indirect)
    assert render_state.has_sky_visibility
    assert render_state.has_indirect_lighting


def test_scene_selects_one_of_directional_rgb_and_sky_only_grids(render_state):
    sky = np.zeros((2, 3, 4), dtype=np.uint8)
    sh = np.ones((*sky.shape, 4, 3), dtype=np.float32)
    sh[..., 1:, :] = (-98304.0, 0.125, -0.5)
    sh.flags.writeable = False
    origin = (0, 0, 0)
    assert not render_state.has_directional_lighting
    render_state.set_sky_visibility(origin, 0.5, sky, sh=sh)
    assert render_state.has_sky_visibility
    assert render_state.has_indirect_lighting
    assert render_state.has_directional_lighting
    render_state.set_sky_visibility(origin, 0.5, sky, np.ones((*sky.shape, 3), dtype=np.float32))
    assert render_state.has_indirect_lighting
    assert not render_state.has_directional_lighting
    render_state.set_sky_visibility(origin, 0.5, sky, sh=None)
    assert render_state.has_sky_visibility
    assert not render_state.has_indirect_lighting
    assert not render_state.has_directional_lighting
    render_state.set_sky_visibility(origin, 0.5, sky, sh=sh)
    render_state.clear_sky_visibility()
    assert not render_state.has_sky_visibility
    assert not render_state.has_indirect_lighting
    assert not render_state.has_directional_lighting


def test_scene_rejects_malformed_directional_light_before_replacing_the_grid(render_state):
    sky = np.zeros((2, 3, 4), dtype=np.uint8)
    sh = np.ones((*sky.shape, 4, 3), dtype=np.float32)
    args = ((0, 0, 0), 0.5, sky)
    render_state.set_sky_visibility(*args, sh=sh)
    with pytest.raises(TypeError):
        render_state.set_sky_visibility(*args, None, sh)
    with pytest.raises(ValueError, match="mutually exclusive"):
        render_state.set_sky_visibility(*args, np.zeros((*sky.shape, 3), dtype=np.float32), sh=sh)
    for bad in (sh.astype(np.float64), sh[:, :, ::-1], sh[..., 0]):
        with pytest.raises(TypeError):
            render_state.set_sky_visibility(*args, sh=bad)
    for shape in ((2, 3, 4, 3, 4), (4, 3, 2, 4, 3), (2, 3, 4, 1, 3)):
        with pytest.raises(ValueError, match="match"):
            render_state.set_sky_visibility(*args, sh=np.ones(shape, dtype=np.float32))
    for plane, invalid in ((0, -0.01), (0, np.inf), (1, np.nan), (2, -np.inf), (3, np.inf)):
        bad = sh.copy()
        bad[-1, -1, -1, plane, 2] = invalid
        with pytest.raises(ValueError, match="finite"):
            render_state.set_sky_visibility(*args, sh=bad)
    # A single XY slice fits, but the four SH planes need four tiles.
    oversize = np.zeros((1, 1025, 2049), dtype=np.uint8)
    with pytest.raises(ValueError, match="atlas"):
        render_state.set_sky_visibility(*args[:2], oversize, sh=np.zeros((*oversize.shape, 4, 3), dtype=np.float32))
    assert render_state.has_directional_lighting

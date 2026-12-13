import numpy as np
import pytest

import termin.bootstrap
from termin.render import scene_render_state
from termin.scene import TcScene


@pytest.fixture
def render_state():
    termin.bootstrap.bootstrap_player()
    scene = TcScene.create("baked-lighting")
    try:
        yield scene_render_state(scene)
    finally:
        scene.destroy()
        termin.bootstrap.shutdown_player()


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

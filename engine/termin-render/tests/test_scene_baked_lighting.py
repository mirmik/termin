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

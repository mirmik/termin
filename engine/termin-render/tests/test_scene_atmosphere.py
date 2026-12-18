"""Scene ownership and persistence of the application's atmosphere."""

import json
from contextlib import contextmanager

import pytest

import termin.bootstrap
from termin.engine import deserialize_scene
from termin.render import Atmosphere, AtmosphereVolume, scene_render_state
from termin.scene import TcScene


@pytest.fixture(autouse=True)
def runtime():
    termin.bootstrap.bootstrap_player()
    yield
    termin.bootstrap.shutdown_player()


@contextmanager
def scene_with_state(data=None):
    scene = TcScene.create("air") if data is None else deserialize_scene(data, "reloaded")
    try:
        yield scene, scene_render_state(scene)
    finally:
        scene.destroy()


def weather():
    air = Atmosphere()
    air.scattering_color = [0.2, 0.6, 1.75]
    air.lower.bottom = -4
    air.lower.top = 6
    air.lower.offset = [-2.5, 1]
    air.lower.velocity = [0.1, -0.02]
    air.lower.noise_scale = 26
    air.lower.feather = 0.3
    air.lower.coverage = 0.8
    air.lower.density = 0.05
    air.upper.bottom = 4
    air.upper.top = 9
    air.upper.offset = [21, 33]
    air.upper.velocity = [-0.5, 0.22]
    air.upper.noise_scale = 48
    air.upper.feather = 0.42
    air.upper.coverage = 0.6
    air.upper.density = 0.18
    air.gap.center = [2, 3, 5]
    air.gap.radii = [2.4, 3.2, 4]
    air.gap.feather = 0.2
    air.gap_layers = Atmosphere.UPPER
    air.local_fog.center = [5, 4, 3]
    air.local_fog.radii = [2, 3, 5]
    air.local_fog.feather = 0.9
    air.local_density = 0.08
    air.local_emission = [0.07, 0.013, 0.0]
    return air


def test_scene_roundtrip_and_explicit_time(tmp_path):
    path = tmp_path / "weather.scene"
    with scene_with_state() as (scene, state):
        assert state.atmosphere is None
        assert state.atmosphere_time is None
        with pytest.raises(ValueError):
            state.atmosphere_time = 1
        air = weather()
        state.atmosphere = air
        # Both directions cross a value boundary, including the nested structs.
        air.upper.top = 30
        snapshot = state.atmosphere
        snapshot.upper.top = 50
        assert state.atmosphere.upper.top == 9
        state.atmosphere_time = -20.00000000001
        written = scene.serialize()
        path.write_text(json.dumps(written, allow_nan=False), encoding="utf-8")
    with scene_with_state(json.loads(path.read_text(encoding="utf-8"))) as (scene, state):
        actual = state.atmosphere
        assert state.atmosphere_time == actual.time_seconds == -20.00000000001
        assert actual.lower.velocity == pytest.approx((0.1, -0.02))
        assert actual.upper.offset == [21, 33]
        assert actual.scattering_color == pytest.approx((0.2, 0.6, 1.75))
        assert actual.gap_layers == Atmosphere.UPPER
        assert actual.local_density == pytest.approx(0.08)
        assert actual.local_emission == pytest.approx((0.07, 0.013, 0.0))
        assert actual.local_fog.center == [5, 4, 3]
        assert actual.gap.radii == pytest.approx((2.4, 3.2, 4))
        assert scene.serialize()["extensions"]["render_state"] == written["extensions"]["render_state"]
        state.atmosphere = None
        assert "atmosphere" not in scene.serialize()["extensions"]["render_state"]


def test_rejected_edits_preserve_previous_medium():
    with scene_with_state() as (scene, state):
        state.atmosphere = weather()
        expected = scene.serialize()
        edits = [weather() for _ in range(11)]
        edits[0].lower.bottom = edits[0].lower.top
        edits[1].upper.density = -0.1
        edits[2].local_fog.radii = (1, 0, 1)
        edits[3].gap.feather = 1.5
        edits[4].lower.velocity = (0, float("inf"))
        edits[5].upper.noise_scale = 0
        edits[6].scattering_color = (1, -1, 1)
        edits[7].gap_layers = 4
        edits[8].upper.coverage = -1
        edits[9].local_density = float("nan")
        edits[10].local_emission = (1, -0.5, 0)
        for invalid in edits:
            with pytest.raises(ValueError):
                state.atmosphere = invalid
        with pytest.raises(ValueError):
            state.atmosphere_time = float("inf")
        assert scene.serialize() == expected


def test_malformed_atmosphere_does_not_discard_scene_lighting():
    with scene_with_state() as (scene, state):
        state.atmosphere = weather()
        state.ambient_intensity = 1.25
        saved = scene.serialize()
    saved["extensions"]["render_state"]["atmosphere"]["upper"]["velocity"] = [3]
    with scene_with_state(saved) as (_, state):
        assert state.atmosphere is None
        assert state.ambient_intensity == 1.25


def test_coloured_moving_volumes_are_value_objects_and_survive_a_round_trip():
    box = AtmosphereVolume()
    box.shape = AtmosphereVolume.BOX
    box.region.center = [-5, 800, -70]
    box.region.radii = [230, 35, 405]
    box.region.feather = 0.4
    box.velocity = [-0.5, 0.25, 0]
    box.density = 0.022
    box.scattering_color = [0.18, 0.35, 0.75]
    glow = AtmosphereVolume()
    glow.emission = [1.5, 0.25, 0]
    a = weather()
    a.volumes = [box, glow]
    box.velocity = [0, 0, 0]
    with scene_with_state() as (scene, state):
        state.atmosphere = a
        state.atmosphere_time = 83
        saved = json.loads(json.dumps(scene.serialize(), allow_nan=False))
    with scene_with_state(saved) as (scene, state):
        actual = state.atmosphere
        assert actual.time_seconds == 83
        assert actual.local_density == pytest.approx(0.08)
        wall, emitter = actual.volumes
        assert wall.shape == AtmosphereVolume.BOX
        assert wall.region.center == [-5, 800, -70]
        assert wall.region.radii == [230, 35, 405]
        assert wall.region.feather == pytest.approx(0.4)
        assert wall.velocity == [-0.5, 0.25, 0]
        assert wall.density == pytest.approx(0.022)
        assert wall.scattering_color == pytest.approx([0.18, 0.35, 0.75])
        assert emitter.shape == AtmosphereVolume.ELLIPSOID
        assert emitter.density == 0
        assert emitter.emission == [1.5, 0.25, 0]
        wall.region.radii = [1, 1, 1]
        assert actual.volumes[0].region.radii == [230, 35, 405]
        with pytest.raises(ValueError):
            state.atmosphere_time = 1e100
        assert state.atmosphere_time == 83
        assert scene.serialize()["extensions"]["render_state"] == saved["extensions"]["render_state"]


def test_volume_capacity_and_invalid_edits_are_atomic():
    with scene_with_state() as (scene, state):
        a = Atmosphere()
        v = AtmosphereVolume()
        v.density = 0.1
        a.volumes = [v] * Atmosphere.MAX_VOLUMES
        state.atmosphere = a
        saved = scene.serialize()
        with pytest.raises(ValueError):
            a.volumes = [v] * (Atmosphere.MAX_VOLUMES + 1)
        assert len(a.volumes) == Atmosphere.MAX_VOLUMES
        a.local_emission = [0, 0, 1]
        with pytest.raises(ValueError):
            state.atmosphere = a
        invalid = [AtmosphereVolume() for _ in range(6)]
        invalid[0].shape = 17
        invalid[1].region.radii = [0, 0, 0]
        invalid[2].scattering_color = [0, -1, 0]
        invalid[3].velocity = [float("inf"), 0, 0]
        invalid[4].density = -0.5
        invalid[5].emission = [float("nan"), 0, 0]
        for volume in invalid:
            a.volumes = [volume]
            with pytest.raises(ValueError):
                state.atmosphere = a
        assert scene.serialize() == saved
    saved["extensions"]["render_state"]["atmosphere"]["volumes"][0]["shape"] = 2
    with scene_with_state(saved) as (_, state):
        assert state.atmosphere is None

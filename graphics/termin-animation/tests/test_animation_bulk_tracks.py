import uuid

import pytest

from termin.animation import TcAnimationClip
from termin.geombase import Quat, Vec3


def _clip() -> TcAnimationClip:
    clip = TcAnimationClip.create("BulkTracks", str(uuid.uuid4()))
    clip.set_tps(1.0)
    clip.set_loop(False)
    return clip


def _track(
    *,
    path="translation",
    interpolation="linear",
    components=3,
    times=None,
    values=None,
    target_node_index=7,
):
    return {
        "target_node_index": target_node_index,
        "path": path,
        "interpolation": interpolation,
        "components": components,
        "times": [0.0, 1.0] if times is None else times,
        "values": [0.0] * components + [1.0] * components if values is None else values,
    }


def test_bulk_tracks_expose_flat_adapter_and_sample_typed_vec3_scale() -> None:
    clip = _clip()
    times = [0.0, 2.0]
    values = [1.0, 2.0, 3.0, 3.0, 6.0, 9.0]
    clip.set_tracks([
        _track(path="scale", times=times, values=values),
    ])

    times[0] = 99.0
    values[0] = 99.0

    assert clip.track_count == 1
    assert clip.duration == pytest.approx(2.0)
    assert clip.tracks == [{
        "target_node_index": 7,
        "path": "scale",
        "interpolation": "linear",
        "components": 3,
        "times": [0.0, 2.0],
        "values": [1.0, 2.0, 3.0, 3.0, 6.0, 9.0],
    }]
    sample = clip.sample_track(0, 1.0)
    assert isinstance(sample, Vec3)
    assert tuple(sample) == pytest.approx([2.0, 4.0, 6.0])


def test_set_tps_recomputes_duration_and_rejects_invalid_values() -> None:
    clip = _clip()
    clip.set_tracks([_track(times=[0.0, 8.0])])
    assert clip.duration == pytest.approx(8.0)

    assert clip.set_tps(4.0) is None
    assert clip.duration == pytest.approx(2.0)

    for value in (0.0, -1.0, float("nan"), float("inf")):
        with pytest.raises(ValueError, match="finite and positive"):
            clip.set_tps(value)
        assert clip.tps == pytest.approx(4.0)
        assert clip.duration == pytest.approx(2.0)


def test_step_track_holds_previous_value_and_changes_at_key_time() -> None:
    clip = _clip()
    clip.set_tracks([
        _track(
            interpolation="step",
            times=[0.0, 1.0, 2.0],
            values=[0.0, 0.0, 0.0, 10.0, 20.0, 30.0, 40.0, 50.0, 60.0],
        ),
    ])

    assert tuple(clip.sample_track(0, 0.75)) == pytest.approx([0.0, 0.0, 0.0])
    assert tuple(clip.sample_track(0, 1.0)) == pytest.approx([10.0, 20.0, 30.0])
    assert tuple(clip.sample_track(0, 1.75)) == pytest.approx([10.0, 20.0, 30.0])
    assert tuple(clip.sample_track(0, 3.0)) == pytest.approx([40.0, 50.0, 60.0])


def test_bulk_track_replacement_is_transactional() -> None:
    clip = _clip()
    original = _track(values=[1.0, 2.0, 3.0, 4.0, 5.0, 6.0])
    clip.set_tracks([original])
    version = clip.version

    invalid = _track(times=[0.0, 1.0], values=[1.0, 2.0])
    with pytest.raises(RuntimeError, match="previous payload was preserved"):
        clip.set_tracks([invalid])

    assert clip.version == version
    assert clip.track_count == 1
    assert clip.tracks[0]["values"] == original["values"]
    assert tuple(clip.sample_track(0, 0.5)) == pytest.approx([2.5, 3.5, 4.5])


def test_rotation_publication_normalizes_owned_values_and_returns_quat() -> None:
    clip = _clip()
    source_values = [0.0, 0.0, 0.0, 2.0, 0.0, 0.0, 3.0, 3.0]
    clip.set_tracks([
        _track(path="rotation", components=4, values=source_values),
    ])

    assert source_values == [0.0, 0.0, 0.0, 2.0, 0.0, 0.0, 3.0, 3.0]
    assert clip.tracks[0]["values"] == pytest.approx([
        0.0,
        0.0,
        0.0,
        1.0,
        0.0,
        0.0,
        2.0 ** -0.5,
        2.0 ** -0.5,
    ])
    sample = clip.sample_track(0, 0.5)
    assert isinstance(sample, Quat)
    assert sum(component * component for component in sample) == pytest.approx(1.0)


def test_cubic_rotation_normalizes_only_values_and_rejects_degenerate_value_transactionally() -> None:
    clip = _clip()
    values = [
        0.0, 0.0, 0.0, 0.0,
        0.0, 0.0, 0.0, 2.0,
        1.0, 2.0, 3.0, 4.0,
        -4.0, -3.0, -2.0, -1.0,
        0.0, 0.0, 3.0, 3.0,
        0.0, 0.0, 0.0, 0.0,
    ]
    track = _track(
        path="rotation",
        interpolation="cubic_spline",
        components=4,
        values=values,
    )
    clip.set_tracks([track])
    published = clip.tracks[0]["values"]
    assert published[:4] == values[:4]
    assert published[8:16] == values[8:16]
    assert published[20:24] == values[20:24]
    assert published[4:8] == pytest.approx([0.0, 0.0, 0.0, 1.0])
    assert published[16:20] == pytest.approx([0.0, 0.0, 2.0 ** -0.5, 2.0 ** -0.5])

    version = clip.version
    invalid = dict(track)
    invalid["values"] = list(values)
    invalid["values"][4:8] = [0.0, 0.0, 0.0, 0.0]
    with pytest.raises(RuntimeError, match="previous payload was preserved"):
        clip.set_tracks([invalid])
    assert clip.version == version
    assert clip.tracks[0]["values"] == published


@pytest.mark.parametrize(
    "track",
    [
        _track(
            interpolation="cubic_spline",
            times=[0.0, 1.0],
            values=[float(value) for value in range(18)],
        ),
        _track(path="weights", components=2, interpolation="cubic_spline", values=[0.25, 0.75] * 6),
    ],
)
def test_unsupported_tracks_are_preserved_exactly_but_sampling_fails(track) -> None:
    clip = _clip()
    clip.set_tracks([track])

    assert clip.tracks[0] == track
    with pytest.raises(RuntimeError, match="sampling is unsupported"):
        clip.sample_track(0, 0.5)


@pytest.mark.parametrize("interpolation", ["linear", "step"])
def test_weight_sample_uses_all_components_and_clamps_time_only(interpolation) -> None:
    clip = _clip()
    clip.set_tps(4.0)
    first = [-1.0, 0.0, 0.5, 2.0, 0.5, 1.0]
    last = [1.0, 2.0, 0.5, 1.0, -0.5, 0.0]
    track = _track(
        path="weights", components=len(first), interpolation=interpolation,
        times=[2.0, 6.0], values=first + last,
    )
    clip.set_tracks([track])
    assert clip.sample_track(0, 0.0) == first
    expected = [0.0, 1.0, 0.5, 1.5, 0.0, 0.5] if interpolation == "linear" else first
    assert clip.sample_track(0, 1.0) == expected
    assert clip.sample_track(0, 1.5) == last
    assert clip.sample_track(0, 99.0) == last
    assert clip.sample_track(0, 1.0) == expected
    assert clip.tracks[0] == track


def test_legacy_channels_remain_available_and_successful_bulk_replace_is_authoritative() -> None:
    from termin.geombase import Vec3

    clip = _clip()
    clip.set_channels([
        {
            "target_name": "Root",
            "translation_keys": [(0.0, Vec3(0.0, 0.0, 0.0))],
            "rotation_keys": [],
            "scale_keys": [],
        }
    ])
    assert clip.channel_count == 1

    clip.set_tracks([_track()])

    assert clip.channel_count == 0
    assert clip.track_count == 1


def test_legacy_channel_parse_failure_preserves_previous_payload() -> None:
    from termin.geombase import Quat, Vec3

    clip = _clip()
    original = [{
        "target_name": "Root",
        "translation_keys": [(0.0, Vec3(1.0, 2.0, 3.0))],
        "rotation_keys": [(0.0, Quat(0.0, 0.0, 0.0, 2.0))],
        "scale_keys": [],
    }]
    clip.set_channels(original)
    version = clip.version

    with pytest.raises(TypeError):
        clip.set_channels([
            original[0],
            {
                "target_name": "Broken",
                "translation_keys": [],
                "rotation_keys": [(0.0, "not-a-quaternion")],
                "scale_keys": [],
            },
        ])

    with pytest.raises(ValueError, match="exactly time and value"):
        clip.set_channels([
            {
                "target_name": "Broken shape",
                "translation_keys": [(0.0, Vec3.zero(), "ignored tail")],
                "rotation_keys": [],
                "scale_keys": [],
            },
        ])

    assert clip.version == version
    assert clip.channel_count == 1
    assert clip.sample(0.0)[0]["translation"] == pytest.approx([1.0, 2.0, 3.0])
    assert clip.sample(0.0)[0]["rotation"] == pytest.approx([0.0, 0.0, 0.0, 1.0])

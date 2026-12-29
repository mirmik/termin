import json
from pathlib import Path
import subprocess
import sys
import uuid

import numpy as np
import pytest

from glb_mesh_fixtures import GlbBuffer, write_glb, write_gltf
from termin.animation import clip_from_glb
from termin.geombase import Quat
from termin.glb import (
    GLBAnimationClip, GLBAnimationTrack, GLBNodeData, GLBSceneData, GLBSkinData,
    NativeStaticMeshDocument,
)
from termin.glb.loader import (
    apply_blender_z_up_fix,
    load_glb_file,
    load_glb_file_normalized,
    normalize_glb_scale,
)


# Each cubic key stores an incoming derivative, a value and an outgoing derivative.
ROTATIONS = np.array([
    [2, 3, 4, 5], [0, 0, 0, 1], [6, 7, 8, 9],
    [-2, -3, -4, -5], [0, 0, 1, 0], [-6, -7, -8, -9],
], dtype=float)
WEIGHTS = np.array([
    [0, 0], [.25, .75], [.1, -.1],
    [.2, -.2], [.6, .4], [0, 0],
], dtype=np.float32)


@pytest.fixture
def animation_gltf(tmp_path: Path) -> Path:
    buffer = GlbBuffer()
    origin = buffer.add([[0, 0, 0]])
    offset = buffer.add([[1, 2, 3]])
    times = buffer.add([0, 1])
    samplers = [
        {"input": times, "output": buffer.add([[1, 2, 3], [7, 8, 9]]), "interpolation": "STEP"},
        {"input": times, "output": buffer.add([[1, 2, 3], [3, 6, 9]]), "interpolation": "LINEAR"},
        {"input": times, "output": buffer.add(ROTATIONS), "interpolation": "CUBICSPLINE"},
        {"input": times, "output": buffer.add(WEIGHTS.ravel()), "interpolation": "CUBICSPLINE"},
    ]
    channels = [
        {"sampler": index, "target": {"node": 0, "path": name}}
        for index, name in enumerate(("translation", "scale", "rotation", "weights"))
    ]
    # A shared position with a different morph-target order needs a separate vertex.
    primitives = [
        {"attributes": {"POSITION": origin}, "targets": [{"POSITION": a}, {"POSITION": b}]}
        for a, b in ((offset, origin), (origin, offset))
    ]
    return write_gltf(
        tmp_path, buffer, scene=0, scenes=[{"nodes": [0]}],
        nodes=[{"name": "Animated", "mesh": 0, "weights": [.125, 1]}],
        meshes=[{"primitives": primitives, "weights": [-.5, .25]}],
        animations=[{"name": "ExactPortable", "samplers": samplers, "channels": channels}],
    )


def test_portable_morph_streams_and_weight_defaults(animation_gltf):
    scene = load_glb_file_normalized(animation_gltf)
    assert scene.nodes[0].weights == [.125, 1.]
    positions = scene.meshes[0].morph_positions
    np.testing.assert_array_equal(positions, [[[1, -3, 2], [0, 0, 0]], [[0, 0, 0], [1, -3, 2]]])
    np.testing.assert_array_equal(scene.meshes[0].morph_weights, [-.5, .25])


@pytest.mark.parametrize("channel, count, error", [
    ("rotation", 5, "malformed rotation output"),
    ("weights", 6, "morph weight count mismatch"),
])
def test_portable_gltf_rejects_truncated_cubic_output(animation_gltf, channel, count, error):
    document = json.loads(animation_gltf.read_text(encoding="utf-8"))
    animation = document["animations"][0]
    index = next(c["sampler"] for c in animation["channels"] if c["target"]["path"] == channel)
    document["accessors"][animation["samplers"][index]["output"]]["count"] = count
    animation_gltf.write_text(json.dumps(document), encoding="utf-8")

    with pytest.raises(ValueError, match=error):
        load_glb_file(animation_gltf)


def _expected_tracks(source):
    return [{
        "target_node_index": 0, "path": track.path, "interpolation": track.interpolation,
        "components": track.components, "times": [0., 1.], "values": track.values.ravel().tolist(),
    } for track in source.tracks]


def test_portable_gltf_preserves_exact_tracks_and_publishes_bulk_payload(animation_gltf):
    [source] = load_glb_file(animation_gltf).animations
    assert source.name == "ExactPortable"
    assert source.duration == pytest.approx(1.0)
    assert [(track.path, track.interpolation, track.components) for track in source.tracks] == [
        ("translation", "step", 3),
        ("scale", "linear", 3),
        ("rotation", "cubic_spline", 4),
        ("weights", "cubic_spline", 2),
    ]
    np.testing.assert_array_equal(source.tracks[0].values, [[1, 2, 3], [7, 8, 9]])
    np.testing.assert_array_equal(source.tracks[1].values, [[1, 2, 3], [3, 6, 9]])
    np.testing.assert_array_equal(source.tracks[2].values, ROTATIONS)
    np.testing.assert_array_equal(source.tracks[3].values, WEIGHTS)

    clip = clip_from_glb(source, str(uuid.uuid4()))
    assert clip.channel_count == 0
    assert clip.track_count == 4
    assert clip.tracks == _expected_tracks(source)
    with pytest.raises(RuntimeError, match="unsupported"):
        clip.sample_track(3, 0.5)


def test_extracted_tanim_reconstructs_exact_gltf_tracks_in_fresh_process(animation_gltf, tmp_path):
    from termin.glb.extractor import extract_animations

    scene = load_glb_file(animation_gltf)
    expected_tracks = _expected_tracks(scene.animations[0])
    [path] = extract_animations(animation_gltf, tmp_path / "extracted", scene)
    assert path.name == "ExactPortable.tanim"
    document = json.loads(path.read_text(encoding="utf-8"))
    assert document["format"] == "termin.animation"
    assert document["version"] == 1
    assert document["tracks"] == expected_tracks
    result = subprocess.run(
        [sys.executable, "-c", """
import json
import sys
from termin.animation import TcAnimationClip, load_animation_clip
assert not TcAnimationClip.from_uuid(sys.argv[2]).is_valid
clip = load_animation_clip(sys.argv[1])
print(json.dumps({
    "name": clip.name, "tps": clip.tps, "loop": clip.loop,
    "tracks": clip.tracks, "duration": clip.duration,
    "step": list(clip.sample_track(0, 0.5)),
    "scale": list(clip.sample_track(1, 0.5)),
}))
""", str(path), document["uuid"]],
        check=True,
        capture_output=True,
        text=True,
        timeout=30,
    )
    assert json.loads(result.stdout) == {
        "name": "ExactPortable", "tps": 1.0, "loop": True,
        "tracks": expected_tracks, "duration": 1.0,
        "step": [1.0, 2.0, 3.0], "scale": [2.0, 4.0, 6.0],
    }


def test_blender_and_scale_fixes_transform_linear_keys_and_cubic_derivatives():
    scene = GLBSceneData()
    scene.root_nodes = [0]
    s = np.sqrt(.5)
    root = GLBNodeData("Armature", [1], None, np.zeros(3), np.array([s, 0, 0, s]), np.full(3, .1))
    joint = GLBNodeData("RootJoint", [], None, np.array([0., 1., 0.]), np.array([-s, 0, 0, s]), np.ones(3))
    scene.nodes = [root, joint]
    scene.skins = [GLBSkinData("Skin", [1], np.eye(4)[None, ...])]
    linear = [
        GLBAnimationTrack(0, root.name, "translation", "linear", 3, [0.], [[0., -1.7, -.4]]),
        GLBAnimationTrack(0, root.name, "rotation", "linear", 4, [0.], root.rotation.copy()),
        GLBAnimationTrack(0, root.name, "scale", "linear", 3, [0.], root.scale.copy()),
        GLBAnimationTrack(1, joint.name, "translation", "linear", 3, [0.], joint.translation.copy()),
    ]
    rows = np.arange(1., 10.).reshape(3, 3)
    cubic = [
        GLBAnimationTrack(0, root.name, "scale", "cubic_spline", 3, [0.], rows.copy()),
        GLBAnimationTrack(1, joint.name, "translation", "cubic_spline", 3, [0.], rows.copy()),
        GLBAnimationTrack(1, joint.name, "rotation", "cubic_spline", 4, [0.], ROTATIONS[:3].copy()),
        GLBAnimationTrack(1, joint.name, "scale", "cubic_spline", 3, [0.], rows.copy()),
    ]
    scene.animations = [GLBAnimationClip("Idle", linear, 0.), GLBAnimationClip("Cubic", cubic, 0.)]

    apply_blender_z_up_fix(scene)
    normalize_glb_scale(scene)

    np.testing.assert_allclose(root.rotation, [0, 0, 0, 1], atol=1e-6)
    np.testing.assert_array_equal(root.scale, [1, 1, 1])
    np.testing.assert_array_equal(linear[0].values[0], [0., -1.7, -.4])
    np.testing.assert_allclose(linear[1].values[0], root.rotation, atol=1e-6)
    np.testing.assert_allclose(linear[2].values[0], root.scale)
    np.testing.assert_allclose(linear[3].values[0], [0., 0., .1])

    np.testing.assert_allclose(cubic[0].values, rows / .1)
    np.testing.assert_allclose(cubic[1].values, rows[:, [0, 2, 1]] * [.1, -.1, .1])
    positive_x = Quat(s, 0., 0., s)
    np.testing.assert_allclose(cubic[2].values, [tuple(positive_x * Quat(row)) for row in ROTATIONS[:3]])
    np.testing.assert_array_equal(cubic[3].values, rows[:, [0, 2, 1]])


@pytest.mark.parametrize("sign", [1.0, -1.0])
def test_glb_quaternion_batch_agrees_with_scalar_sign_and_preserves_raw_rows(sign):
    s = np.sqrt(0.5) * sign
    left = Quat(s, 0., 0., s)
    # Negative stride, opposite signs, a zero derivative and non-unit tangents.
    rows = np.array([
        [0., 0., 0., 0.], [2., 3., 4., 5.], [0., 0., 0., 1.],
        [0., 0., 0., -1.], [-6., 7., -8., 9.],
    ])[::-1]
    before = rows.copy()
    x, y, z, w = rows.T
    expected = s * np.column_stack((x + w, y - z, y + z, w - x))

    canonical = left.left_multiply_rows(rows)
    bridge = NativeStaticMeshDocument._quaternion_left_multiply(tuple(left), rows)
    scalar = [tuple(left * Quat(row)) for row in rows]

    np.testing.assert_array_equal(rows, before)
    np.testing.assert_allclose(scalar, expected, atol=1e-14)
    for result in (canonical, bridge):
        assert result.dtype == np.float64
        assert not np.shares_memory(result, rows)
        np.testing.assert_allclose(result, expected, atol=1e-14)


@pytest.mark.parametrize("convert_to_z_up,blender_z_up_fix", [
    (True, False), (False, True), (True, True),
])
def test_native_and_portable_pose_corrections_preserve_cubic_rotation_tangents(
    animation_gltf, convert_to_z_up, blender_z_up_fix,
):
    document = json.loads(animation_gltf.read_text(encoding="utf-8"))
    binary = animation_gltf.parent / document["buffers"][0]["uri"]
    native_path = write_glb(animation_gltf.with_suffix(".glb"), document, binary.read_bytes())
    expected = ROTATIONS.copy()
    if convert_to_z_up:
        expected = expected[:, [0, 2, 1, 3]]
        expected[:, 1] *= -1.0
    if blender_z_up_fix:
        x, y, z, w = expected.T
        expected = np.sqrt(.5) * np.column_stack((x - w, y + z, z - y, w + x))

    flags = {"convert_to_z_up": convert_to_z_up, "blender_z_up_fix": blender_z_up_fix}
    portable = load_glb_file_normalized(animation_gltf, **flags)
    native = NativeStaticMeshDocument(native_path).build_animation_clip(0, str(uuid.uuid4()), **flags)
    portable_rows = portable.animations[0].tracks[2].values
    native_rows = np.asarray(native.tracks[2]["values"]).reshape(-1, 4)
    for rows in (portable_rows, native_rows):
        np.testing.assert_allclose(rows, expected, atol=1e-6)

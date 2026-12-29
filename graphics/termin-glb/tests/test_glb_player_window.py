"""GLB animation probes that create a real Player window."""

import os
from pathlib import Path
import subprocess
import sys

import numpy as np
import pytest

from glb_mesh_fixtures import write_animated_color_glb


pytestmark = pytest.mark.skipif(
    sys.platform.startswith("linux") and not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")),
    reason="Windowed GLB pixel tests require a desktop or xvfb-run",
)


def _capture_frames(tmp_path: Path, backend: str | None = None):
    write_animated_color_glb(tmp_path / "colors.glb", morphs=backend is not None)
    command = [sys.executable, Path(__file__).with_name("skinned_color_player.py"), tmp_path]
    if backend is not None:
        command.append(backend)
    result = subprocess.run(command, timeout=120, capture_output=True, text=True)
    output = result.stdout + result.stderr
    assert result.returncode == 0 and "[ERROR]" not in output and "playback for path=" not in output, output
    return [np.load(tmp_path / f"frame{i}.npy") for i in range(5 if backend is not None else 2)]


def test_skinned_color_in_player(tmp_path):
    centers = []
    for rgb in _capture_frames(tmp_path):
        samples = []
        heights = []
        for strip in np.split(rgb, 3, axis=1):
            mask = strip.max(axis=2) > 0.05
            assert mask.sum() > 200
            heights.append(np.nonzero(mask)[0].mean())
            samples.append(np.median(strip[mask], axis=0))
        left, neutral, expected = samples
        np.testing.assert_allclose(left, expected, atol=.02)
        assert neutral[1] > neutral[0] * 1.25 and neutral[2] > .1
        assert left[0] > .05 and left[2] < .02
        centers.append(np.array(heights))
    assert np.all(np.abs(centers[1] - centers[0]) > 15)


@pytest.mark.parametrize("backend", ["cgltf", "python"])
def test_skinned_morphs_in_player(tmp_path, backend):
    frames = _capture_frames(tmp_path, backend)
    centers = []
    for frame in frames:
        pair = []
        for half in np.split(frame, 2, axis=1):
            y, x = np.nonzero(half.max(axis=2) > .05)
            assert len(x) > 200
            pair.append([x.mean(), y.mean()])
        centers.append(pair)
    centers = np.asarray(centers)
    # At .75 the left instance has moved .54 units right from x=-.96.
    # The right one remains at x=.96. Both follow the joint along Z.
    left, right = centers[:, 0], centers[:, 1]
    assert left[1, 0] - left[0, 0] > 30
    np.testing.assert_allclose(left[2, 0] - left[0, 0], (left[1, 0] - left[0, 0]) / 3, atol=1)
    np.testing.assert_allclose(right[:, 0], right[0, 0], atol=1)
    assert abs(left[1, 1] - left[0, 1]) > 25
    np.testing.assert_allclose(left[:, 1], right[:, 1], atol=1)
    np.testing.assert_allclose(frames[1], frames[3], atol=1.e-5)
    np.testing.assert_allclose(frames[0], frames[4], atol=1.e-5)

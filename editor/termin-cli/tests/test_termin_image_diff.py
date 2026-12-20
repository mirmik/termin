"""Exercise the installed command with no active graphics session or project."""

import json
import os
from pathlib import Path
import subprocess

import numpy as np
import pytest

from termin.image import decode_rgba8_file, write_png_rgba8_file


SDK_BIN = Path(__file__).resolve().parents[3] / "sdk" / "bin"
TERMIN = SDK_BIN / ("termin.exe" if os.name == "nt" else "termin")


def run_diff(cwd, *args):
    env = os.environ.copy()
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "TERMIN_PYTHON_OVERLAY"):
        env.pop(key, None)
    return subprocess.run(
        [TERMIN, "image-diff", *args], cwd=cwd, env=env, capture_output=True, text=True, timeout=30,
    )


def test_installed_diff_limits_mask_and_json(tmp_path):
    ref = tmp_path / "night shift.png"
    actual = tmp_path / "shift.png"
    before = np.zeros((2, 3, 4), dtype=np.uint8)
    before[..., 3] = 255
    write_png_rgba8_file(ref, before)
    original = ref.read_bytes()
    after = before.copy()
    after[0, 0, 0] = 3
    after[0, 1, 0] = 140
    after[1, 1, 3] = 245
    after[:, 2, :] = 255
    write_png_rgba8_file(actual, after)
    mask = before.copy()
    mask[:, 2] = 255
    write_png_rgba8_file(tmp_path / "fps.png", mask)

    args = (ref.name, actual.name, "--mask", "fps.png", "--tolerance", "3", "--max-changed", "0.25")
    failure = run_diff(tmp_path, *args, "-o", "diff.png")
    assert failure.returncode == 1, failure.stderr
    report = json.loads(failure.stdout)
    assert report["passed"] is False
    assert report["channels"] == "RGBA"
    assert report["compared_pixels"] == 4 and report["ignored_pixels"] == 2
    assert report["changed_pixels"] == 2 and report["changed_fraction"] == 0.5
    assert report["max_delta"] == 140
    assert report["mean_absolute_error"] == 153 / 16
    assert report["changed_bounds"] == [1, 0, 2, 2]
    diff = decode_rgba8_file(tmp_path / "diff.png").to_numpy()
    np.testing.assert_array_equal(diff[0, 1], [255, 140, 32, 255])
    assert not np.array_equal(diff[0, 1], diff[0, 2])

    boundary = run_diff(tmp_path, *args, "--ignore-alpha", "--output", "accepted.png")
    assert boundary.returncode == 0, boundary.stderr
    report = json.loads(boundary.stdout)
    assert report["passed"] is True and report["channels"] == "RGB"
    assert report["changed_fraction"] == 0.25
    assert report["changed_bounds"] == [1, 0, 2, 1]
    assert (tmp_path / "accepted.png").is_file()
    assert ref.read_bytes() == original


def test_installed_diff_rejects_bad_inputs_without_replacing_baseline(tmp_path):
    ref = tmp_path / "baseline.png"
    write_png_rgba8_file(ref, [[[255, 255, 255, 255]]])
    original = ref.read_bytes()
    (tmp_path / "broken.png").write_bytes(original[:18])
    write_png_rgba8_file(tmp_path / "wide.png", np.zeros((1, 2, 4), dtype=np.uint8))
    cases = [
        (("missing.png", ref.name), "missing.png"),
        ((ref.name, "broken.png"), "broken.png"),
        ((ref.name, "wide.png"), "shapes differ"),
        ((ref.name, ref.name, "--mask", ref.name), "excludes every pixel"),
        ((ref.name, ref.name, "-o", ref.name), "overwrite"),
    ]
    for args, message in cases:
        result = run_diff(tmp_path, *args)
        assert result.returncode == 125, result
        assert message in result.stderr and not result.stdout
        assert ref.read_bytes() == original
        assert not (tmp_path / "missing.png").exists()


@pytest.mark.parametrize("option, value", [("--max-changed", "nan"), ("--max-changed", "1.1"), ("--tolerance", "-1")])
def test_bad_limit_is_usage_error(tmp_path, option, value):
    result = run_diff(tmp_path, "a.png", "b.png", option, value)
    assert result.returncode == 2 and option in result.stderr

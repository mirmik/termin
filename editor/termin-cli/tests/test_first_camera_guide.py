"""Run the first-camera guide with the installed SDK, without opening a window."""

import json
from math import atan2, cos, sin
import os
from pathlib import Path
import shutil
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[3]
GUIDE = ROOT / "docs" / "first-camera"


@pytest.mark.full(reason="run the complete camera guide at three viewpoints")
def test_harbor_camera_in_play(tmp_path):
    def run(tool, *args):
        executable = ROOT / "sdk" / "bin" / (tool + ".exe" if os.name == "nt" else tool)
        result = subprocess.run(
            [executable, *args], cwd=tmp_path, text=True, capture_output=True, timeout=60,
        )
        assert result.returncode == 0, result.stdout + result.stderr
        return result.stdout

    shutil.copyfile(GUIDE / "harbor.py", tmp_path / "harbor.py")
    run("termin", "init", "--name", "Harbor")
    for x in (0, 4, -4):
        scene = f"View{x}.scene"
        run("termin_python", "harbor.py", str(x))
        run("termin", "play", scene, "--windowed", "--width", "960", "--height", "540", "--dry-run")
        report = json.loads(run("termin", "inspect", scene, "--search", "CameraComponent", "--details"))
        camera, = report["entities"]
        target, = report["render_targets"]
        viewport, = report["viewports"]
        assert viewport["display_name"] == "Main"
        assert viewport["render_target"]["name"] == target["name"]
        assert target["camera_uuid"] == camera["uuid"]
        assert camera["pose"]["position"] == [x, -8, 2]
        # Turn from +Y towards (0, 0, 2) around the vertical axis.
        half_angle = atan2(x, 8) / 2
        assert camera["pose"]["rotation"] == pytest.approx([0, 0, sin(half_angle), cos(half_angle)])
        lens = camera["components"][0]["data"]
        assert lens["fov_mode"] == "FixVertical"
        assert lens["fov_y_degrees"] == 54

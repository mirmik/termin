"""Exercise the camera example and GPU uniforms in a real windowed Player."""

import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys

import pytest


@pytest.mark.full
@pytest.mark.skipif(sys.platform != "linux", reason="Uses Xvfb and Vulkan lavapipe")
def test_color_grading_profile_survives_pipeline_replacement(tmp_path):
    if not shutil.which("xvfb-run") or not shutil.which("xauth"):
        pytest.skip("Xvfb and xauth are required")
    icd = next(Path("/usr/share/vulkan/icd.d").glob("lvp_icd*.json"), None)
    if icd is None:
        pytest.skip("Vulkan lavapipe is required")

    example = Path(__file__).resolve().parents[3] / "examples/color_grading/create_project.py"
    project = tmp_path / "Grading"
    runpy.run_path(str(example))["create_project"](project)
    probe = Path(__file__).parent / "fixtures/color_grading_probe.py"
    shutil.copyfile(probe, project / "grading/probe.py")
    with (project / "grading/__init__.py").open("a", encoding="utf-8") as file:
        file.write("\nfrom .probe import GradingProbe\n")
    scene = project / "Grading.scene"
    data = json.loads(scene.read_text(encoding="utf-8"))
    camera = next(e for e in data["scene"]["entities"] if e["name"] == "Camera")
    camera["components"].append({"type": "GradingProbe", "data": {}})
    scene.write_text(json.dumps(data), encoding="utf-8")

    env = dict(os.environ)
    env.pop("TERMIN_PYTHON_OVERLAY", None)
    env.update(XDG_CONFIG_HOME=str(tmp_path / "config"), SDL_VIDEODRIVER="x11",
               VK_DRIVER_FILES=str(icd), VK_ICD_FILENAMES=str(icd), TERMIN_BACKEND="vulkan",
               TERMIN_PLAYER_MCP="0")
    result = subprocess.run(
        ["timeout", "--kill-after=5", "60", "xvfb-run", "-a", "-s", "-screen 0 640x480x24 -nolisten tcp",
         Path(sys.executable).with_name("termin"), "play", "--project", project,
         "--windowed", "--width", "320", "--height", "240"],
        cwd=tmp_path, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
    )
    assert result.returncode == 0, result.stdout
    assert "GRADING neutral -> dusk -> recreated dusk -> neutral" in result.stdout, result.stdout

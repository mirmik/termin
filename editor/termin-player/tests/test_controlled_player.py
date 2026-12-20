"""Process checks for the installed windowed Player, isolated from the editor."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import numpy as np
import pytest

from termin.image import decode_rgba8_file
from termin.project import make_default_scene


FIXTURES = Path(__file__).parent / "fixtures"
REPO = Path(__file__).resolve().parents[3]


def install_probe(project):
    package = project / "controlled_probe"
    package.mkdir(parents=True)
    (project / "controlled_probe.pymodule").write_text(
        "name: controlled_probe\ntype: python\nroot: .\npackages: [controlled_probe]\n"
    )
    shutil.copyfile(FIXTURES / "controlled_probe.py", package / "__init__.py")


def write_project(project, background):
    install_probe(project)
    (project / "Probe.terminproj").write_text('{"name":"Probe","version":1}')
    settings = project / "project_settings"
    settings.mkdir()
    (settings / "project.json").write_text(json.dumps({
        "entry_scene": "A.scene",
        "background_scene_loading": background,
        "application": {"id": "org.example.controlled"},
    }))
    for name in ("A", "B"):
        data = make_default_scene()
        scene = data["scene"]
        camera = next(e for e in scene["entities"] if e["name"] == "Camera")
        camera["name"] = name
        camera["components"].append({"type": "ControlledProbe", "data": {}})
        scene["extensions"]["render_mount"]["viewport_configs"][0]["name"] = name + "View"
        (project / f"{name}.scene").write_text(json.dumps(data))


def run_player(tmp_path, command, **options):
    if sys.platform != "linux" or not all(shutil.which(exe) for exe in ("xvfb-run", "Xvfb", "xauth")):
        pytest.skip("Requires Linux with Xvfb")
    icd = next(Path("/usr/share/vulkan/icd.d").glob("lvp_icd*.json"), None)
    if icd is None:
        pytest.skip("Requires Vulkan lavapipe")
    env = dict(os.environ)
    env.pop("TERMIN_PYTHON_OVERLAY", None)
    env.update(XDG_CONFIG_HOME=str(tmp_path / "config"), SDL_VIDEODRIVER="x11",
               VK_DRIVER_FILES=str(icd), VK_ICD_FILENAMES=str(icd), TERMIN_BACKEND="vulkan",
               TERMIN_PLAYER_MCP="0", **options)
    # xvfb-run merges stderr into stdout. Keep the CLI result separate.
    result = subprocess.run(
        ["timeout", "--kill-after=5", "150", "xvfb-run", "-a", "-s", "-screen 0 640x480x24 -nolisten tcp",
         "sh", "-c", 'exec "$@" 2>player.log', "player", *command],
        cwd=tmp_path, env=env, capture_output=True, text=True,
    )
    log = tmp_path / "player.log"
    if log.exists():
        result.stderr += log.read_text()
    return result


@pytest.mark.full
@pytest.mark.parametrize("background", [False, True])
def test_controlled_player(tmp_path, background):
    project = tmp_path / "source project"
    write_project(project, background)
    result = run_player(tmp_path, [sys.executable, "-I", FIXTURES / "drive_controlled.py", project])
    assert result.returncode == 0 and "CONTROLLED OK" in result.stdout, result.stdout + result.stderr


def copy_showcase(tmp_path, name, *, hud=False):
    example = Path("test-projects") / name
    project = tmp_path / example
    shutil.copytree(REPO / example, project, ignore=shutil.ignore_patterns("dist", "build", ".*"))
    install_probe(project)
    path = project / "Scenes" / "Main.scene"
    data = json.loads(path.read_text())
    camera = next(e for e in data["scene"]["entities"] if e["name"] == "Main Camera")
    camera["components"].extend({"type": name, "data": {}} for name in ("ControlledProbe", "RenderCountProbe"))
    if hud:
        add_marker(project, camera)
    path.write_text(json.dumps(data))
    return project


@pytest.mark.full
def test_documented_player_series(tmp_path):
    copy_showcase(tmp_path, "desktop-physics-showcase")
    script = REPO / "docs" / "diagnostics" / "player_series.py"
    result = run_player(tmp_path, [sys.executable, "-I", script], PROBE_TRACE="1")
    assert result.returncode == 0, result.stdout + result.stderr
    # One activation update. The probe moves the game camera away on the third step.
    draws = [line.split()[1:] for line in result.stdout.splitlines() if line.startswith("DRAW ")]
    assert [int(count) for count, *_ in draws] == [1, 1, 1, 1, 1, 31, 61, 91]
    eyes = [tuple(map(float, xyz)) for _, *xyz in draws[1:]]
    assert eyes[:3] == [(-15, -15, 10), (15, -15, 10), (0, 2, 22)]
    assert eyes[3:] == [(0, -19, 8)] * 4
    output, = tmp_path.glob("shots-*")
    views = sorted(output.glob("view-*.png"))
    assert [path.stem for path in views] == ["view-01-left", "view-02-right", "view-03-top"]
    steps = sorted(output.glob("step-*.png"))
    assert [path.stem for path in steps] == ["step-0000", "step-0030", "step-0060", "step-0090"]
    assert len({path.read_bytes() for path in views + steps}) == 7


def add_marker(project, camera):
    uid = "0c840c8b-9695-40b5-a3d8-aef5a60a5aaf"
    (project / "mark.uiscript.meta").write_text(json.dumps({"uuid": uid}))
    (project / "mark.uiscript").write_text("""uiscript: 2
root:
  type: termin.gui.OverlayLayout
  name: hud
  children:
    - type: termin.gui.Panel
      name: marker
      anchor: top-left
      layout:
        width: 32
        height: 24
      background_color: [1, 0, 0, 1]
    - type: termin.gui.Panel
      name: cover
      anchor: top-left
      offset: [16, 4]
      layout: {width: 20, height: 12}
      background_color: [0, 1, 0, 1]
    - type: termin.gui.Panel
      name: partial
      anchor: top-left
      offset: [-5, 28]
      layout: {width: 12, height: 8}
      background_color: [0, 0, 1, 1]
    - type: termin.gui.Panel
      name: outside
      anchor: top-left
      offset: [-32, 0]
      layout: {width: 8, height: 8}
      background_color: [0, 1, 0, 1]
""")
    camera["components"].append({"type": "UIComponent", "data": {
        "enabled": True, "priority": 100, "input_source_mask": 0,
        "ui_layout": {"name": "mark", "kind": "ui_document", "type": "uuid", "uuid": uid, "role": "ui_document"},
    }})


@pytest.fixture
def hud_project(tmp_path):
    return copy_showcase(tmp_path, "deferred-prototype-showcase", hud=True)


@pytest.mark.full
def test_capture_stages(tmp_path, hud_project):
    result = run_player(tmp_path, [sys.executable, "-I", FIXTURES / "drive_stages.py", hud_project])
    assert result.returncode == 0 and "STAGES OK" in result.stdout, result.stdout + result.stderr
    with (tmp_path / "bloom.exr").open("rb") as stream:
        assert stream.read(4) == b"\x76\x2f\x31\x01"


@pytest.mark.full
@pytest.mark.parametrize("size", [(320, 200), (512, 384)])
def test_capture_widget(tmp_path, hud_project, size):
    command = [sys.executable, "-I", FIXTURES / "drive_widgets.py", hud_project, *map(str, size)]
    result = run_player(tmp_path, command)
    assert result.returncode == 0 and "WIDGETS OK" in result.stdout, result.stdout + result.stderr


@pytest.mark.full
def test_preview_play_captures_requested_game_frame(tmp_path):
    project = tmp_path / "source project"
    write_project(project, background=True)
    path = project / "B.scene"
    scene = json.loads(path.read_text())
    camera = next(e for e in scene["scene"]["entities"] if e["name"] == "B")
    add_marker(project, camera)
    path.write_text(json.dumps(scene))
    output = tmp_path / "game frames" / "shot.png"
    command = [Path(sys.executable).with_name("termin"), "preview", path, "--play",
               "--size", "240x160", "--dt", "0.125", "-o", output, "--frames"]
    frames = []
    for count in (0, 3):
        result = run_player(tmp_path, [*command, str(count)], PROBE_TRACE="1")
        assert result.returncode == 0 and result.stdout.strip() == str(output), result.stdout + result.stderr
        trace = [line for line in result.stderr.splitlines() if line.startswith("PROBE ")]
        assert trace == ["PROBE B 0.0 -"] + ["PROBE B 0.125 B"] * count, result.stderr
        pixels = decode_rgba8_file(output).to_numpy().copy()
        assert pixels.shape == (160, 240, 4)
        assert tuple(pixels[8, 8, :3]) == (255, 0, 0), (pixels[8, 8], result.stderr)
        frames.append(pixels)
    assert np.count_nonzero(frames[0][40:120] != frames[1][40:120]) > 1000
    previous = output.read_bytes()
    result = run_player(tmp_path, [*command, "3"], PROBE_QUIT="1")
    assert result.returncode == 1 and "Player quit after 1/3 steps" in result.stderr, result.stderr
    assert not result.stdout and output.read_bytes() == previous
    path.write_text("{")
    result = run_player(tmp_path, [*command, "0"])
    assert result.returncode == 1 and "Cannot initialize Player" in result.stderr, result.stderr
    assert not result.stdout and output.read_bytes() == previous

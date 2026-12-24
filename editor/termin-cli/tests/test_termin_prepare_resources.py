"""Exercise source preparation through the installed SDK from outside the project."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

from termin.project import make_default_scene


CLI = Path(sys.executable).with_name("termin.exe" if os.name == "nt" else "termin")
PLAY = ("play", "--headless", "--frames", "1", "--no-stdlib-sync")
BUILD = ("build", "dev")


@pytest.fixture
def project(tmp_path):
    root = tmp_path / "Story project"
    settings = root / "project_settings"
    settings.mkdir(parents=True)
    (root / "Story.terminproj").write_text('{"name":"Story","version":1}')
    scene = make_default_scene()
    entities = scene["scene"]["entities"]
    scene["scene"]["entities"] = [entity for entity in entities if entity["name"] == "Camera"]
    (root / "Main.scene").write_text(json.dumps(scene))
    profile = {
        "target": {"kind": "desktop", "os": "linux", "arch": "x86_64"},
        "configuration": "dev",
        "content": {
            "entry_scene": "Main.scene", "scenes": ["Main.scene"],
            "resources": {"include": ["story.resources.json"]},
        },
        "runtime": {"backends": ["vulkan"]},
    }
    (settings / "build_profiles.json").write_text(json.dumps({"version": 2, "profiles": {"dev": profile}}))
    (root / "story.resources.json").write_text('{"json_files":["story.json"]}')
    (settings / "prepare_resources.json").write_text('{"module":"tools.story"}')
    (root / "tools").mkdir()
    (root / "tools/__init__.py").touch()
    shutil.copyfile(Path(__file__).parent / "fixtures/story.py", root / "tools/story.py")
    (root / "pilot.talk").write_text("Welcome")
    return root


def _run(project, *args, code=0, calls=1, prefix=()):
    env = os.environ.copy()
    env.pop("TERMIN_PYTHON_OVERLAY", None)
    env["APPDATA" if os.name == "nt" else "XDG_CONFIG_HOME"] = str(project.parent / "config")
    result = subprocess.run(
        [*prefix, CLI, args[0], "--project", project, *args[1:]], cwd=project.parent, env=env,
        text=True, capture_output=True, timeout=120,
    )
    assert result.returncode == code, result.stdout + result.stderr
    assert result.stdout.count("Preparing story") == calls, result.stdout
    return result


def test_play_prepares_once_and_preserves_unchanged_output(project):
    output = project / "story.json"
    _run(project, *PLAY)
    assert json.loads(output.read_bytes()) == {"lines": ["Welcome"]}
    os.utime(output, (1000000000, 1000000000))
    before = output.stat().st_mtime_ns
    _run(project, *PLAY)
    assert output.stat().st_mtime_ns == before
    (project / "pilot.talk").write_text("Changed")
    _run(project, *PLAY)
    assert json.loads(output.read_bytes()) == {"lines": ["Changed"]}
    output.unlink()
    _run(project, "run", "dev", "--mode", "project", *PLAY[1:])
    assert json.loads(output.read_bytes()) == {"lines": ["Changed"]}


def test_preparation_is_opt_in_and_skips_queries(project):
    _run(project, "play", "--dry-run", calls=0)
    _run(project, *BUILD, "--dry-run", calls=0)
    _run(project, "run", "dev", "--mode", "project", "--show-monitor", calls=0)
    (project / "project_settings/prepare_resources.json").unlink()
    _run(project, *PLAY, calls=0)
    assert not (project / "story.json").exists()


@pytest.mark.parametrize("command", [PLAY, ("play", "--windowed", "--no-stdlib-sync"), BUILD])
def test_generator_failure_stops_before_play_or_export(project, command):
    (project / "story.json").write_text("{}")
    (project / "pilot.talk").write_text("Welcome\n\n")
    result = _run(project, *command, code=23)
    assert "pilot.talk:2: empty line" in result.stderr
    assert "tools.story" in result.stderr and str(project) in result.stderr
    assert "Scene loaded:" not in result.stderr
    assert not (project / "dist").exists()
    assert (project / "story.json").read_text() == "{}"


@pytest.mark.parametrize("config", ["{", "[]", "{}", '{"module":1}', '{"module":"tools/story.py"}',
                                     '{"module":"tools.story","args":[]}'])
def test_invalid_settings_stop_play(project, config):
    (project / "project_settings/prepare_resources.json").write_text(config)
    result = _run(project, *PLAY, code=1, calls=0)
    assert "prepare_resources.json" in result.stderr and str(project) in result.stderr


def test_missing_generator_stops_build_before_project_preflight(project):
    (project / "tools/story.py").unlink()
    (project / "Main.scene").unlink()
    result = _run(project, *BUILD, code=1, calls=0)
    assert "tools.story" in result.stderr and str(project) in result.stderr
    assert not (project / "dist").exists()


@pytest.mark.full
@pytest.mark.skipif(sys.platform != "linux", reason="Linux desktop package")
def test_desktop_build_exports_current_json_and_package_skips_generator(project, monkeypatch):
    output = project / "story.json"
    output.write_text("{}")
    (project / "pilot.talk").write_text("Updated")
    packaged = project / "dist/dev/package/data/story.json"
    _run(project, *BUILD)
    assert json.loads(packaged.read_bytes()) == {"lines": ["Updated"]}
    output.unlink()
    _run(project, *BUILD)
    assert output.read_bytes() == packaged.read_bytes()

    (project / "pilot.talk").write_text("\n")
    _run(project, "run", "dev", "--show-monitor", calls=0)
    lavapipe = next(Path("/usr/share/vulkan/icd.d").glob("lvp_icd*.json"), None)
    if lavapipe and shutil.which("xvfb-run"):
        monkeypatch.setenv("VK_DRIVER_FILES", str(lavapipe))
        monkeypatch.setenv("SDL_VIDEODRIVER", "x11")
        _run(project, "run", "dev", "--", "--exit-after-frames", "1",
             prefix=("xvfb-run", "-a"), calls=0)

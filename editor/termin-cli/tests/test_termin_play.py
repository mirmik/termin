import json
import os
from pathlib import Path
import subprocess

import pytest


SDK_BIN = Path(__file__).resolve().parents[3] / "sdk" / "bin"
TERMIN = SDK_BIN / ("termin.exe" if os.name == "nt" else "termin")


def test_project_play_entry_and_explicit_scene_override(tmp_path):
    (tmp_path / "Demo.terminproj").write_text("{}")
    for name in ("menu.scene", "editing.scene"):
        (tmp_path / name).write_text("{}")
    settings = tmp_path / "project_settings"
    settings.mkdir()
    (settings / ".editor_state.json").write_text(json.dumps({"last_scene": "editing.scene"}))
    project = settings / "project.json"

    def play(*args):
        return subprocess.run([str(TERMIN), "play", *args, "--dry-run"], cwd=tmp_path,
                              capture_output=True, text=True)

    assert "Entry scene: editing.scene" in play().stdout
    project.write_text(json.dumps({"entry_scene": "menu.scene"}))
    assert "Entry scene: menu.scene" in play().stdout
    assert "Entry scene: editing.scene" in play("editing.scene").stdout
    project.write_text(json.dumps({"entry_scene": "missing.scene"}))
    failed = play()
    assert failed.returncode != 0 and "entry_scene" in failed.stderr


def test_play_scene_and_monitor_in_either_order(tmp_path):
    (tmp_path / "Demo.terminproj").write_text("{}")
    (tmp_path / "main.scene").write_text("{}")
    for args in (["--monitor", "2", "main.scene"], ["main.scene", "--monitor=2"]):
        result = subprocess.run(
            [str(TERMIN), "play", *args, "-W800", "--dry-run", "--", "--title=demo game"],
            cwd=tmp_path, check=True, capture_output=True, text=True,
        )
        assert "Entry scene: main.scene" in result.stdout
        assert "--monitor 2 -W 800 --title=demo game" in result.stdout


@pytest.mark.parametrize(("args", "error"), [
    (["--monitor"], "missing value for --monitor"),
    (["--unknown=7"], "unknown option: --unknown"),
    (["--dry-run=false"], "option does not take a value: --dry-run"),
])
def test_play_argument_errors(tmp_path, args, error):
    result = subprocess.run([str(TERMIN), "play", *args], cwd=tmp_path, capture_output=True, text=True)
    assert result.returncode == 2
    assert error in result.stderr


def test_play_monitor_preference_is_persistent_without_a_project(tmp_path):
    env = os.environ.copy()
    env["APPDATA" if os.name == "nt" else "XDG_CONFIG_HOME"] = str(tmp_path / "config")
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)

    def play(*args):
        return subprocess.run(
            [str(TERMIN), "play", *args], cwd=tmp_path, env=env,
            capture_output=True, text=True, check=True,
        ).stdout

    assert "automatic" in play("--show-monitor")
    play("--set-monitor", "Desk Monitor")
    assert "Desk Monitor" in play("--show-monitor")
    play("--set-monitor=--Desk = Monitor")
    assert "--Desk = Monitor" in play("--show-monitor")

    project = tmp_path / "project"
    project.mkdir()
    (project / "Demo.terminproj").write_text("{}")
    (project / "main.scene").write_text("{}")
    assert "--use-saved-monitor" in play("--project", str(project), "--dry-run")

    play("--set-monitor", "2")
    assert "Saved play monitor: 2" in play("--show-monitor")
    play("--clear-monitor")
    assert "automatic" in play("--show-monitor")


@pytest.mark.parametrize("args", [
    ["--mcp-token", "sample-value"],
    ["--mcp-token=-sample-value"],
    ["--", "--mcp-token=sample-value"],
    ["--", "--mcp-token", "sample-value"],
])
def test_play_omits_mcp_token_from_printed_command(tmp_path, args):
    (tmp_path / "Demo.terminproj").write_text("{}")
    (tmp_path / "main.scene").write_text("{}")
    result = subprocess.run(
        [str(TERMIN), "play", "--dry-run", "--mcp", *args, "--mcp-port", "0"],
        cwd=tmp_path, check=True, capture_output=True, text=True,
    )
    assert "sample-value" not in result.stdout + result.stderr
    assert "--mcp-token" in result.stdout
    assert "--mcp-port 0" in result.stdout


def test_run_project_uses_relative_identity_for_profile_and_explicit_scene(tmp_path):
    root = tmp_path / "Harbor town"
    (root / "Scenes").mkdir(parents=True)
    (root / "Demo.terminproj").write_text("{}")
    for path in ("Scenes/Port.scene", "Other.scene"):
        (root / path).write_text(json.dumps({"scene": {"entities": []}}))

    settings = root / "project_settings"
    settings.mkdir()
    (settings / "build_profiles.json").write_text(json.dumps({
        "version": 2,
        "profiles": {"coast": {
            "target": {"kind": "desktop", "os": "linux", "arch": "x86_64"},
            "configuration": "dev",
            "content": {"entry_scene": "Scenes/Port.scene", "scenes": ["Scenes/Port.scene"]},
            "runtime": {"backends": ["vulkan"]},
        }},
    }))

    def launch(*options):
        return subprocess.run(
            [str(TERMIN), "run", "coast", "--mode", "project", "--headless", "--frames", "0",
             "--no-stdlib-sync", "--no-modules", "--no-assets", *options],
            cwd=root, capture_output=True, text=True, timeout=30,
        )

    for options, scene in [
        ([], "Scenes/Port.scene"),
        (["--scene", str(root / "Other.scene")], "Other.scene"),
    ]:
        result = launch(*options)
        assert result.returncode == 0, (result.stdout, result.stderr)
        assert f"Entry scene: {scene}\n" in result.stdout
        assert f"--scene {scene} " in result.stdout
        assert f"Scene loaded: {scene}" in result.stderr

    outside = tmp_path / "Other.scene"
    outside.write_text("{}")
    rejected = launch("--dry-run", "--scene", str(outside))
    assert rejected.returncode == 2
    assert "outside project root" in rejected.stderr
    assert not (root / "dist").exists()

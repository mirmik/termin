import json
import os
from pathlib import Path
import subprocess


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

    project = tmp_path / "project"
    project.mkdir()
    (project / "Demo.terminproj").write_text("{}")
    (project / "main.scene").write_text("{}")
    assert "--use-saved-monitor" in play("--project", str(project), "--dry-run")

    play("--set-monitor", "2")
    assert "Saved play monitor: 2" in play("--show-monitor")
    play("--clear-monitor")
    assert "automatic" in play("--show-monitor")

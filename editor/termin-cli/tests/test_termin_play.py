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

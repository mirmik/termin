"""Create a tiny, editable Player project with a camera-local grading profile."""

import argparse
import json
from pathlib import Path
import shutil

from termin.project import make_default_scene


def create_project(root: Path) -> None:
    root.mkdir(parents=True, exist_ok=False)
    (root / "Grading.terminproj").write_text('{"name": "Grading", "version": 1}\n', encoding="utf-8")
    (root / "grading.pymodule").write_text(
        "name: grading\ntype: python\nroot: .\npackages: [grading]\n", encoding="utf-8"
    )
    module = root / "grading"
    module.mkdir()
    shutil.copyfile(Path(__file__).with_name("profile_component.py"), module / "__init__.py")

    document = make_default_scene()
    camera = next(e for e in document["scene"]["entities"] if e["name"] == "Camera")
    camera["components"].append({"type": "ColorGradingComponent", "data": {"method": 2}})
    camera["components"].append({"type": "CameraGrade", "data": {}})
    (root / "Grading.scene").write_text(json.dumps(document, indent=2), encoding="utf-8")
    settings = root / "project_settings"
    settings.mkdir()
    (settings / "project.json").write_text(json.dumps({
        "entry_scene": "Grading.scene",
        "player_window": {"fullscreen": False, "width": 960, "height": 540},
    }, indent=2), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path, help="New directory for the example")
    create_project(parser.parse_args().project)

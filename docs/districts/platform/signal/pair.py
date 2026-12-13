"""Make two source projects for a comparison of the Port lamp. Run from the repository root."""
import argparse
import json
from pathlib import Path
import shutil


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="a new directory")
    args = parser.parse_args()
    source = Path("editor/termin-app/docs")
    port = source / "compass/Port.scene"
    document = json.loads(port.read_text(encoding="utf-8"))
    lamp = next(e for e in document["scene"]["entities"] if e["name"] == "Beacon5")
    renderer = next(c for c in lamp["components"] if c["type"] == "MeshRenderer")
    paint = renderer["data"]["_overridden_material_data"]["phases_uniforms"][1]
    if paint["u_emission_intensity"] != 1.65:
        raise ValueError("the reference lamp has changed")
    paint["u_emission_intensity"] = 0.0

    args.directory.mkdir(parents=True)
    for variant in ("lit", "dim"):
        root = args.directory / variant
        (root / "Scenes").mkdir(parents=True)
        (root / "project_settings").mkdir()
        (root / "Port.terminproj").write_text('{"version":1,"name":"Port"}\n', encoding="utf-8")
        shutil.copyfile(source / "launch/build_profiles.json", root / "project_settings/build_profiles.json")
        scene = root / "Scenes/Port.scene"
        if variant == "lit":
            shutil.copyfile(port, scene)
        else:
            scene.write_text(json.dumps(document, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()

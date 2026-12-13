"""Read the interactive diagrams against scene data, recorded poses and actual pixels."""

import json
from pathlib import Path

from browser_smoke import decode_png
from .browser import Reader, check


def sample_column(image: Path) -> dict:
    width, height, channels, rows = decode_png(image.read_bytes())
    check((width, height) == (960, 432), f"{image.name}: unexpected preview size {width}×{height}")

    def color(x, y):
        return list(rows[y][x * channels:x * channels + 3])

    # The SDK recorder uses a patch of open sky as its reference, not a fixed palette index.
    colors = [color(420, y) for y in range(206, 227)]
    return {"colors": colors, "count": colors.count(color(480, 220))}


def figures(reader: Reader) -> None:
    compass = reader.root / "termin-app/compass"
    viewpoints = json.loads((compass / "viewpoints.json").read_bytes())
    entities = json.loads((compass / "Port.scene").read_bytes())["scene"]["entities"]
    boxes = {e["name"]: {"uuid": e["uuid"], "bounds": [round(n, 9) for n in e["pose"]["position"] + e["scale"]]}
             for e in entities if e["name"] not in {"Light", "Camera"}}
    gap = reader.root / "districts/editor/gap"
    samples = {p.name: sample_column(p) for p in sorted(gap.glob("[0-9]-[0-9].png"))}
    for width in (1340, 320):
        reader.size(width, dark=width == 320)
        reader.open("port/index.html")
        reader.probe("port", boxes=boxes, scan=width == 1340)
        reader.open("termin-app/orientation-cube/index.html")
        reader.probe("compass", poses=viewpoints)
        reader.open("termin-app/lamp/index.html")
        reader.probe("lamp")
        reader.open("districts/editor/gap/index.html")
        reader.probe("gap", samples=samples)
        reader.open("models/pendulum/index.html")
        reader.probe("pendulum")
        reader.verify()
        print(f"  {width}px: {len(boxes)} parts, {len(viewpoints)} camera poses, lamp, "
              f"45 readings from {len(samples)} PNGs, 3 pendulum pairs", flush=True)

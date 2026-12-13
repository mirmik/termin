"""Measure one column of forty-five Port previews with the installed Termin SDK."""

import argparse
import json
from hashlib import sha256
from pathlib import Path
from shutil import copyfile
from tempfile import TemporaryDirectory

from termin.image import decode_rgba8_file
from termin.scene_preview import PreviewCamera, PreviewFrame, render_frames

HEIGHT = 432
COLUMN = 420
LEVELS = (0.72, 0.36, 0.18, 0.09, 0.045)


def render_port(source, output):
    output.mkdir(parents=True, exist_ok=False)
    frames = []
    for zoom, radius in enumerate(LEVELS):
        for step in range(9):
            z = -0.10125 + step / 8 * 2 * radius / HEIGHT
            camera = PreviewCamera(
                eye=(0, 0.875, z), target=(1.05, 0.875, z),
                projection="orthographic", ortho_size=radius,
            )
            frames.append(PreviewFrame(output / f"{zoom}-{step}.png", camera, (960, HEIGHT)))

    with TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = root / "Port.terminproj"
        project.write_text('{"name":"Port","version":1}', encoding="utf-8")
        copyfile(source, root / "Port.scene")
        render_frames(project, "Port.scene", frames)

    # In this view the space between Deck9 and Deck10 shows the background.
    reports = []
    unique = {}
    palette = []
    samples = []
    for frame in frames:
        pixels = decode_rgba8_file(frame.output).to_numpy()
        sky = pixels[220, 480, :3]
        rows = [y for y in range(206, 227) if (pixels[y, COLUMN, :3] == sky).all()]
        digest = sha256(frame.output.read_bytes()).digest()
        png = unique.setdefault(digest, frame.output.name)
        column = []
        for pixel in pixels[206:227, COLUMN, :3]:
            rgb = pixel.tolist()
            if rgb not in palette:
                palette.append(rgb)
            column.append(palette.index(rgb))
        samples.append([png, column])
        reports.append({
            "png": frame.output.name,
            "z": frame.camera.eye[2],
            "ortho_size": frame.camera.ortho_size,
            "rows": rows,
        })
    (output / "rows.json").write_text(json.dumps(reports, indent=2) + "\n", encoding="utf-8")
    # The reader can open the same data from file:// without fetching JSON.
    data = {"palette": palette, "samples": samples}
    script = "const pierColumns = " + json.dumps(data, separators=(",", ":")) + ";\n"
    (output / "columns.js").write_text(script, encoding="utf-8")
    print("ortho_size   shift in eighths of one pixel (0 ... 8)")
    for i, radius in enumerate(LEVELS):
        print(f"{radius:10.3f}  ", *(len(r["rows"]) for r in reports[i * 9:i * 9 + 9]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scene", type=Path, help="Original Port.scene")
    parser.add_argument("output", type=Path, help="New directory for PNGs and rows.json")
    args = parser.parse_args()
    render_port(args.scene, args.output)

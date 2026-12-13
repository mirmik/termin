"""Make both views of the Termin cover from the same trusted Port.scene."""

import argparse
from copy import deepcopy
import json
from math import hypot
from pathlib import Path

from termin.scene_preview import PreviewCamera, PreviewFrame, render_frames

EYE_OFFSET = (3.55, -7, 4.2)
VIEWS = {
    # width in pixels, half height in metres, point under the centre of the frame
    "type": (1600, 1.98, (-.98, -.497, .47)),
    "port": (768, 2.24, (.09, .046, .06)),
}
HEIGHT = 640
CUBE = "00000000-0000-0000-0003-000000000001"
LAMP = "Beacon5"

GLYPHS = {
    # Bottom left corner, width and height in blocks
    "T": [
        ("Post1_0", 0, 6.55, 1.95, 1.45), ("Post1_1", 1.95, 6.55, 1.7, 1.45),
        ("Post1_2", 3.65, 6.55, 1.95, 1.45), ("Post-1_0", 1.95, 4.4, 1.7, 2.15),
        ("Post-1_1", 1.95, 2.2, 1.7, 2.2), ("Post-1_2", 1.95, 0, 1.7, 2.2),
    ],
    "e": [
        ("Deck0", 5.85, .95, 1.36, 3.9), ("Deck1", 6.65, 4.85, 1.58, 1.05),
        ("Deck2", 8.23, 4.85, 1.77, 1.05), ("Deck3", 9.55, 3.45, 1.35, 1.4),
        ("Deck4", 7.17, 2.42, 3.73, 1.03), ("Deck5", 6.65, 0, 1.85, .95),
        ("Deck6", 8.5, 0, 1.8, .95), ("Deck7", 9.53, .95, 1.37, .68),
    ],
    "r": [
        ("Ferry0", 12, 0, 1.48, 2.4), ("Band", 12, 2.4, 1.48, 2.25),
        ("Beacon7", 12, 4.65, 1.48, 1.25), ("Ferry9", 13.48, 3.92, .85, 1.14),
        ("Ferry7", 14.33, 4.65, 1.55, 1.25),
    ],
    "m": [
        ("Deck8", 16.8, 0, 1.42, 4.4), ("Deck9", 16.8, 4.4, 1.42, 1.5),
        ("Crate", 18.22, 3.93, .9, 1.05), ("Deck10", 19.12, 4.67, 1.28, 1.23),
        ("Deck11", 19.92, 0, 1.42, 2.3), ("Deck12", 19.92, 2.3, 1.42, 2.37),
        ("Ferry8", 21.34, 3.93, .9, 1.05), ("Ferry11", 22.24, 4.67, 1.23, 1.23),
        ("Ferry12", 23.04, 0, 1.42, 4.67),
    ],
    "i": [
        ("Beacon0", 25.72, 0, 1.6, .74), ("Beacon1", 25.72, .74, 1.6, 1.53),
        ("Beacon2", 25.72, 2.27, 1.6, 1.3), ("Beacon3", 25.72, 3.57, 1.6, 1.51),
        ("Beacon4", 25.72, 5.08, 1.6, .82),
    ],
    "n": [
        ("Ferry5", 28.58, 0, 1.48, .81), ("Ferry1", 28.58, .81, 1.48, 2.64),
        ("Ferry4", 28.58, 3.45, 1.48, 1.22), ("Ferry10", 28.58, 4.67, 1.48, 1.23),
        ("Ferry3", 30.06, 3.93, .9, 1.05), ("Beacon6", 30.96, 4.67, 1.87, 1.23),
        ("Ferry6", 32.23, 3.45, 1.48, 1.22), ("Ferry2", 32.23, .81, 1.48, 2.64),
        ("Pier", 32.23, 0, 1.48, .81),
    ],
}


def prepare(document):
    scene = document["scene"]
    entities = {e["name"]: e for e in scene["entities"]}
    if len(entities) != len(scene["entities"]):
        raise ValueError("Port must have unique entity names")
    entities.pop("Camera")
    light = entities.pop("Light")
    # Turn the sun halfway around Z to illuminate the other bank.
    a, b, c, d = light["pose"]["rotation"]
    light["pose"]["rotation"] = [-b, a, d, -c]
    light["components"][0]["data"]["color"] = [1, .96, .91]
    state = scene["extensions"]["render_state"]
    state["lighting"]["ambient_intensity"] = .28
    state["skybox"]["top_color"] = state["skybox"]["bottom_color"] = [.29, .445, .63]
    for name, entity in entities.items():
        mesh = entity["components"][0]["data"]["mesh"]
        if mesh["uuid"] != CUBE or entity["pose"]["rotation"] != [0, 0, 0, 1]:
            raise ValueError(f"{name} must be an unrotated Cube")
    return entities


def typeset(entities):
    """Put the strip of type along camera right. The lamp stays in place."""
    ex, ey, _ = EYE_OFFSET
    right = (-ey / hypot(ex, ey), ex / hypot(ex, ey))
    x0, y0, z0 = entities[LAMP]["pose"]["position"]
    letters = {LAMP: "i"}
    for letter, rectangles in GLYPHS.items():
        for name, u, v, w, h in rectangles:
            if name in letters:
                raise ValueError(f"Duplicate block {name}")
            letters[name] = letter
            across = (u + w / 2 - 26.52) * .254
            above = (v + h / 2 - 7.5) * .335
            block = entities[name]
            block["pose"]["position"] = [
                x0 + across * right[0], y0 + across * right[1], z0 + above,
            ]
            block["scale"] = [(w - .053) * .254 * right[0], .37, (h - .053) * .335]
    if letters.keys() != entities.keys():
        raise ValueError("Typesetting did not use every block")
    return letters


def render(directory, name, document):
    width, radius, target = VIEWS[name]
    eye = tuple(c + d for c, d in zip(target, EYE_OFFSET, strict=True))
    camera = PreviewCamera(eye, target, projection="orthographic", ortho_size=radius)
    root = directory / name
    root.mkdir()
    project = root / "Port.terminproj"
    project.write_text('{"name":"Port","version":1}\n', encoding="utf-8")
    (root / "Port.scene").write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
    view = dict(eye=eye, target=target, radius=radius, size=[width, HEIGHT])
    (root / "view.json").write_text(json.dumps(view) + "\n", encoding="utf-8")
    frame = PreviewFrame(directory / f"{name}.png", camera, (width, HEIGHT))
    render_frames(project, "Port.scene", [frame])


def generate(source, directory):
    port = json.loads(source.read_text(encoding="utf-8"))
    title = deepcopy(port)
    original = prepare(port)
    arranged = prepare(title)
    letters = typeset(arranged)
    directory.mkdir(parents=True, exist_ok=False)
    render(directory, "type", title)
    render(directory, "port", port)

    def box(entity):
        return [round(n, 9) for n in entity["pose"]["position"] + entity["scale"]]

    parts = [
        dict(name=name, uuid=entity["uuid"], letter=letters[name],
             type=box(arranged[name]), port=box(entity))
        for name, entity in original.items()
    ]
    data = dict(offset=EYE_OFFSET, height=HEIGHT, views=VIEWS, parts=parts)
    script = "const portCover = " + json.dumps(data, separators=(",", ":")) + ";\n"
    (directory / "parts.js").write_text(script, encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scene", type=Path, help="Trusted Port.scene from the documentation")
    parser.add_argument("output", type=Path, help="New directory for pictures and both projects")
    args = parser.parse_args()
    generate(args.scene.resolve(), args.output.resolve())

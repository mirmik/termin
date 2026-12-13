"""Reproduce the book's examples from offsets.cpp and two shader manifests."""

import hashlib
import json
from pathlib import Path
import struct
import sys

# Each example uses a complete sidecar, including resources omitted by a different target.
EXAMPLES = [
    ("Освещение и тени", "vulkan", "termin-engine-standard-deferred-lighting", "fragment", "shadow_block", 2064),
    ("Цвет", "vulkan", "termin-runtime-default-color", "vertex", "per_frame", 128),
    ("Глубина", "vulkan", "termin-engine-depth", "vertex", "per_frame", 136),
    ("Выбор объекта", "vulkan", "termin-engine-id", "vertex", "per_frame", 112),
    ("Цвет выбора", "vulkan", "termin-engine-id", "fragment", "id_pick", 0),
    ("Статическая сетка", "vulkan", "termin-engine-static-mesh", "vertex", "u_push", 128),
    ("Свечение", "opengl330", "termin-engine-bloom-downsample", "fragment", "u_texture", 0),
    ("Свечение", "webgpu", "termin-engine-bloom-downsample", "fragment", "u_texture", 0),
]


def read_probe(lines):
    blocks = {}
    payload = None
    for line in lines:
        tag, *parts = line.split()
        if tag == "block":
            resource, size = parts
            fields = []
            blocks[resource] = (int(size), fields)
        elif tag == "field":
            name, offset, length = parts
            fields.append((name, int(offset), int(length)))
        elif tag == "bytes":
            payload = bytes.fromhex(parts[0])
        else:
            raise ValueError(f"Unrecognized data from offsets.cpp: {tag}")
    if payload is None or len(payload) != blocks["shadow_block"][0]:
        raise ValueError("Missing or incomplete shadow block")
    check = {
        0: ("i", 2),
        16: ("4f", 1, 0, 0, -2),
        80: ("4f", 1, 0, 0, -3),
        1040: ("8i", 3, 0, 0, 0, 3, 0, 0, 0),
        1312: ("i", 1),
        1552: ("f", 0.25),
        1824: ("f", 32),
        2064: ("4f", 0, 1, 0, 5),
        2080: ("4f", 1 / 2048, 1 / 1024, 0, 0),
        2096: ("4f", 1 / 1024, 1 / 512, 0, 0),
    }
    for offset, (fmt, *values) in check.items():
        if struct.unpack_from("<" + fmt, payload, offset) != tuple(values):
            raise ValueError(f"Unexpected shadow data at byte {offset}")
    return blocks, payload.hex()


def sidecars(roots):
    result = {}
    for root in roots:
        manifest = json.loads((root / "builtin-shader-artifacts.json").read_bytes())
        for entry in manifest["artifacts"]:
            key = (entry["target"], entry["uuid"], entry["stage"])
            if key in result:
                raise ValueError(f"Duplicate shader stage: {key}")
            result[key] = (root / entry["layout"], entry["layout_sha256"])
    return result


def examples(roots, probe):
    blocks, payload = read_probe(probe)
    available = sidecars(roots)
    checked = set()
    records = []
    for label, target, uuid, stage, name, byte in EXAMPLES:
        path, digest = available[target, uuid, stage]
        data = path.read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(f"Mismatched layout SHA-256: {path}")
        layout = json.loads(data)
        if (layout["target"], layout["stage"]) != (target, stage):
            raise ValueError(f"Wrong stage for {path}")
        resources = {resource["name"]: resource for resource in layout["resources"]}
        if not 0 <= byte < max(resources[name]["size"], 1):
            raise ValueError(f"Invalid initial byte for {name} in {path}")
        for key in blocks.keys() & resources.keys():
            if key == "per_frame" and uuid != "termin-runtime-default-color":
                continue  # Smaller per-pass structures deliberately have the same resource name.
            item = resources[key]
            fields = [(f["name"], f["offset"], f["size"]) for f in item["fields"]]
            if blocks[key] != (item["size"], fields):
                raise ValueError(f"C++ and shader fields differ for {key} in {path}")
            checked.add(key)
        records.append(dict(label=label, file=path.name, layout=layout, resource=name, byte=byte))
    if checked != blocks.keys():
        raise ValueError(f"Unchecked C++ blocks: {blocks.keys() - checked}")
    return dict(examples=records, shadow=payload)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit("Pass roots containing builtin-shader-artifacts.json and pipe offsets.cpp into stdin")
    value = examples([Path(arg) for arg in sys.argv[1:]], sys.stdin)
    text = json.dumps(value, ensure_ascii=False, separators=(",", ":"))
    print('document.getElementById("shader-layout").samples = ' + text + ";")

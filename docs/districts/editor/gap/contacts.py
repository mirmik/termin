"""Check the unit cubes of Port.scene in a full termin inspect --details report."""

import itertools
import json
import sys

CUBE = "00000000-0000-0000-0003-000000000001"


def millimetres(metres):
    value = 1000 * metres
    if abs(value - round(value)) > 1e-8:
        raise ValueError(f"{metres} m is outside the millimetre grid")
    return round(value)


def bounds(report):
    if not report["ok"] or report["matched"] != len(report["entities"]):
        raise ValueError("Expected a complete inspection report")
    boxes = {}
    for item in report["entities"]:
        name = item["path"]
        if any(not isinstance(c, dict) for c in item["components"]):
            raise ValueError("Run termin inspect with --details")
        meshes = [c["data"]["mesh"] for c in item["components"] if c["type"] == "MeshComponent"]
        if not meshes:
            continue
        if len(meshes) != 1 or meshes[0]["uuid"] != CUBE:
            raise ValueError(f"{name} must use the built-in Cube")
        if "/" in name or name in boxes or item["pose"]["rotation"] != [0, 0, 0, 1]:
            raise ValueError(f"Expected a distinct unrotated root object, got {name}")
        # A coordinate or size is a whole number of mm. A face can be at 0.5 mm.
        centre = [2 * millimetres(x) for x in item["pose"]["position"]]
        size = [millimetres(x) for x in item["scale"]]
        if len(centre) != 3 or len(size) != 3 or min(size) <= 0:
            raise ValueError(f"Invalid dimensions for {name}")
        boxes[name] = [(c - s, c + s) for c, s in zip(centre, size, strict=True)]
    if len(boxes) != 43:
        raise ValueError("Expected all 43 boxes of Port.scene")
    return boxes


def groups(boxes, allowance):
    # Signed gap along the most separated axis, in half millimetres.
    clusters = [{name} for name in boxes]
    pairs = 0
    for a, b in itertools.combinations(boxes, 2):
        gap = max(max(lo, u) - min(hi, v) for (lo, hi), (u, v) in zip(boxes[a], boxes[b], strict=True))
        if gap <= allowance:
            pairs += 1
            first = next(group for group in clusters if a in group)
            second = next(group for group in clusters if b in group)
            if first is not second:
                first.update(second)
                clusters.remove(second)
    return pairs, sorted(map(len, clusters), reverse=True)


if __name__ == "__main__":
    boxes = bounds(json.load(sys.stdin))
    for upper, lower in (("Beacon0", "Deck10"), ("Crate", "Deck2"), ("Band", "Deck2")):
        gap = boxes[upper][2][0] - boxes[lower][2][1]
        print(upper, lower, f"{gap / 2:+.1f} mm")
    for allowance in (-1, 0, 4, 5):
        pairs, sizes = groups(boxes, allowance)
        print(f"{allowance / 2:+.1f} mm: {pairs} pairs, {len(sizes)} groups {sizes}")

"""Sample a floor and a canopy. Use --benchmark for a 1345 by 1025 grid."""

import argparse
import json
import sys
from time import perf_counter

import numpy as np

from termin.lighting import StaticVisibility


def square(x: float, y: float, z: float, half: float) -> list:
    a = (x - half, y - half, z)
    b = (x + half, y - half, z)
    c = (x + half, y + half, z)
    d = (x - half, y + half, z)
    return [[a, b, c], [c, d, a]]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--benchmark", action="store_true", help="Measure the full grid under 63 canopies")
    args = parser.parse_args()

    geometry = square(0, 0, 0, 24)
    if args.benchmark:
        for y in range(-15, 16, 5):
            for x in range(-20, 21, 5):
                geometry.extend(square(x, y, 1, 1.5))
        points = np.zeros((1025, 1345, 3), dtype=np.float32)
        points[:, :, 0] = np.linspace(-21, 21, 1345)
        points[:, :, 1] = np.linspace(-16, 16, 1025)[:, None]
        points = points.reshape(-1, 3)
    else:
        geometry.extend(square(0, 0, 1, 1.5))
        points = np.array([[-2, 0, 0], [0, 0, 0], [2, 0, 0]], dtype=np.float32)

    triangles = np.array(geometry, dtype=np.float32)
    normals = np.zeros_like(points)
    normals[:, 2] = 1
    start = perf_counter()
    field = StaticVisibility(triangles)
    built = perf_counter()
    sky = field.hemisphere(points, normals, samples=64, radius=8)
    sampled = perf_counter()
    left = field.directional(points, normals, (-1, 0, 1))
    right = field.directional(points, normals, (1, 0, 1))
    end = perf_counter()
    result = {
        "triangles": len(triangles),
        "points": len(points),
        "build_seconds": built - start,
        "hemisphere_seconds": sampled - built,
        "two_directions_seconds": end - sampled,
    }
    if not args.benchmark:
        result.update(sky=sky.tolist(), left=left.tolist(), right=right.tolist())
    if sys.platform in ("linux", "darwin"):
        import resource

        peak = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
        result["process_peak_mib"] = peak / (1024 if sys.platform == "linux" else 1024**2)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()

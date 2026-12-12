"""Check cross-module type identity and the points used by the diagram."""

import json
from math import dist, inf, isclose, nan
import sys

import harbor
from termin.geombase import Vec3


def measure():
    lamp = Vec3(1.05, 0.95, 1.45)
    level = -0.60
    points = []
    for cm in range(601):
        eye = Vec3(-3.46, 6.50, cm / 100)
        point = harbor.glint(eye, lamp, level)
        reverse = harbor.glint(lamp, eye, level)
        assert type(point) is Vec3
        assert point.z == level
        assert dist(point, reverse) < 1e-12
        # The two segments have the same angle to the surface normal.
        left = dist((eye.x, eye.y), (point.x, point.y)) / (eye.z - level)
        right = dist((lamp.x, lamp.y), (point.x, point.y)) / (lamp.z - level)
        assert isclose(left, right, rel_tol=1e-12)
        points.append(tuple(point))

    assert dist(points[513], (-0.138367609, 2.412403599, level)) < 1e-9
    for bad in (Vec3(inf, 0, 1), Vec3(0, 0, nan), Vec3(0, 0, level), Vec3(0, 0, -1)):
        try:
            harbor.glint(bad, lamp, level)
        except ValueError:
            continue
        raise AssertionError(f"accepted invalid eye {bad}")
    return points


if __name__ == "__main__":
    points = measure()
    if sys.argv[1:] == ["--json"]:
        print(json.dumps(points, allow_nan=False))
    elif not sys.argv[1:]:
        print(f"{len(points)} positions, same Vec3, equal angles, invalid inputs rejected")
    else:
        sys.exit("usage: check.py [--json]")

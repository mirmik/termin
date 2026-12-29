from collections import Counter
from itertools import product
from math import sqrt

import pytest

from termin.editor_core.orientation_cube_geometry import build_orientation_cube
from termin.geombase import Vec3


def _faces_outward(a, b, c, normal):
    origin = Vec3(*a)
    return (Vec3(*b) - origin).cross(Vec3(*c) - origin).dot(Vec3(*normal)) > 0


def test_cube_has_one_patch_per_direction():
    patches = build_orientation_cube()
    assert len(patches) == len({p.key for p in patches}) == 26
    expected = {tuple(v / sqrt(sum(x * x for x in values)) for v in values)
                for values in product((-1, 0, 1), repeat=3) if any(values)}
    assert {p.direction for p in patches} == expected


def test_mesh_is_closed_and_wound_outward():
    edges = Counter()
    for patch in build_orientation_cube():
        for ia, ib, ic in patch.triangles:
            a, b, c = (patch.vertices[i] for i in (ia, ib, ic))
            assert _faces_outward(a, b, c, patch.direction)
            for edge in ((a, b), (b, c), (c, a)):
                edges[edge] += 1
    assert all(count == 1 and edges[(b, a)] == 1 for (a, b), count in edges.items())


def test_face_labels_are_outward_and_inside_face_bounds():
    patches = build_orientation_cube()
    faces = [p for p in patches if p.label]
    assert {p.label for p in faces} == {"N", "S", "E", "W", "TOP", "BOTTOM"}
    for patch in faces:
        assert patch.label_triangles
        for vertex in patch.label_vertices:
            assert Vec3(*vertex).dot(Vec3(*patch.direction)) == pytest.approx(1.002)
            assert all(abs(vertex[i]) < 0.76 for i in range(3) if patch.direction[i] == 0)
        for ia, ib, ic in patch.label_triangles:
            a, b, c = (patch.label_vertices[i] for i in (ia, ib, ic))
            assert _faces_outward(a, b, c, patch.direction)
    assert next(p for p in faces if p.key == "NORTH").tooltip == "North (+Y)"


@pytest.mark.parametrize("half_extent,bevel", [(0, .2), (-1, .2), (float("inf"), .2),
                                             (1, 0), (1, 1), (1, float("nan"))])
def test_invalid_dimensions_are_rejected(half_extent, bevel):
    with pytest.raises(ValueError):
        build_orientation_cube(half_extent, bevel)

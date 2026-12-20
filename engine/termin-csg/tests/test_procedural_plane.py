"""Round trips and rejection policy for editable CSG sketch frames."""

import json
from math import inf, nan, radians

import pytest

from termin.csg import ProceduralMeshDocument, ProceduralPlane, evaluate_document
from termin.csg.document_edit import finish_draft_path, set_sketch_plane, start_sketch_draft
from termin.csg.document_raycast import raycast_document
from termin.geombase import Quat, Ray3, Vec3


@pytest.mark.parametrize(
    "plane",
    [
        ProceduralPlane(),
        ProceduralPlane((4, -5, 6), (0, 0, 1), (0, 1, 0)),
        ProceduralPlane((4, -5, 6), (0.6, 0.8, 0), (-0.48, 0.36, 0.8)),
        ProceduralPlane.from_points([(1, 2, 3), (2, 3, 5), (1, 0, 8)]),
    ],
)
def test_plane_projection_and_json_round_trip(plane):
    uv = (1.25, -5.75)
    point = plane.unproject(uv)
    assert plane.project(point) == pytest.approx(uv, abs=1.0e-12)
    assert plane.unproject(plane.project(point)) == pytest.approx(point, abs=1.0e-12)
    assert plane.project(Vec3(point) + Vec3(plane.normal) * 7.0) == pytest.approx(uv)
    data = plane.to_dict()
    assert set(data) == {"origin", "x_axis", "y_axis"}
    assert all(type(v) is list and len(v) == 3 for v in data.values())
    assert ProceduralPlane.from_dict(json.loads(json.dumps(data))).to_dict() == data


@pytest.mark.parametrize(
    ("field", "value"),
    [
        ("origin", [0, inf, 0]),
        ("x_axis", [nan, 0, 0]),
        ("y_axis", [0, -inf, 0]),
        ("x_axis", [0, 0, 0]),
        ("x_axis", [2, 0, 0]),
        ("y_axis", [1, 0, 0]),
        ("y_axis", [0.6, 0.8, 0]),
        ("x_axis", [1, 2]),
    ],
)
def test_invalid_plane_rejected_before_edit_and_on_deserialization(field, value):
    document = ProceduralMeshDocument()
    document.add_contour_from_points([(0, 0, 0), (1, 0, 0), (0, 1, 0)])
    saved = document.to_dict()
    sketch = document.items[0]
    with pytest.raises(ValueError):
        set_sketch_plane(document, sketch.id, ProceduralPlane(**{field: value}))
    invalid = document.to_dict()
    invalid["items"][0]["plane"][field] = value
    with pytest.raises(ValueError):
        ProceduralMeshDocument.from_dict(invalid)
    assert document.to_dict() == saved


def test_plane_owns_its_basis_and_does_not_expose_mutable_aliases():
    axis = Vec3.unit_x()
    plane = ProceduralPlane(x_axis=axis)
    axis.x = 2.0
    frame = plane.frame
    frame.basis.x.y = 5.0
    frame.translation.x = -1.0
    assert plane == ProceduralPlane()
    with pytest.raises(AttributeError):
        plane.y_axis = (0.0, 0.0, 0.0)


def test_degenerate_contour_rejected_but_straight_vertical_path_has_a_frame():
    document = ProceduralMeshDocument()
    points = [(1, 2, 3), (1, 2, 4), (1, 2, 6)]
    assert document.add_contour_from_points(points) is None
    assert document.add_contour_from_points([points[0], points[0], points[2]]) is None
    assert document.add_contour_from_points([*points, (0, nan, 0)]) is None
    assert not document.items
    draft = start_sketch_draft(purpose="wall")
    draft.points = points[:]
    assert finish_draft_path(document, draft).success
    sketch, = document.items
    assert sketch.path_points(sketch.paths[0]) == points


def test_mixed_xyz_rotation_after_oblique_extrusion_and_before_translation():
    plane = ProceduralPlane((3, -2, 7), (0.6, 0.8, 0), (0, 0, 1))
    document = ProceduralMeshDocument()
    document.add_contour_on_plane_from_points(
        [plane.unproject(p) for p in [(0, 0), (4, 0), (4, 3), (0, 3)]], plane
    )
    vector = Vec3(2, -1, 1)
    operation = document.add_extrude_operation(vector=tuple(vector))
    operation.params.update(rotation=[23, -31, 57], center=[3, 4, 5])
    data = document.to_dict()
    restored = ProceduralMeshDocument.from_dict(json.loads(json.dumps(data)))
    assert restored.to_dict() == data

    rotation = (
        Quat.from_axis_angle(Vec3.unit_z(), radians(57))
        * Quat.from_axis_angle(Vec3.unit_y(), radians(-31))
        * Quat.from_axis_angle(Vec3.unit_x(), radians(23))
    )
    top = rotation.rotate(Vec3(plane.unproject((1, 2))) + vector) + Vec3(3, 4, 5)
    result, = evaluate_document(restored)
    assert result.point_transform((1, 2, vector.norm())) == pytest.approx(tuple(top), abs=1.0e-12)
    outward = rotation.rotate(Vec3(plane.normal))
    hit = raycast_document(restored, Ray3(top + outward, -outward))
    assert hit is not None
    assert hit.point == pytest.approx(tuple(top), abs=1.0e-6)
    assert hit.normal == pytest.approx(tuple(outward), abs=1.0e-6)
    assert restored.to_dict() == data

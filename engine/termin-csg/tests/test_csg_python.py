from math import isclose

import numpy as np
import pytest

from termin.base import Action, MouseButton
from termin.gui_native import TreeDropPosition

from termin.csg import (
    CsgEditorController,
    OPERATION_KIND_WALL,
    Point2,
    ProceduralMeshDocument,
    document_to_mesh3,
    document_to_tc_mesh,
    evaluate_document,
    extrude,
    make_box,
    operation_spec,
    ordered_boolean_operation_specs,
    ordered_primitive_specs,
    primitive_spec,
    to_mesh3,
)
from termin.csg.cad import box, circle, mesh, rect
from termin.csg.cad_app import CadApp
from termin.csg.cad_model import StandaloneCsgModel
from termin.csg.cad_state import CadState, load_cad_state, save_cad_state
from termin.csg.cad_viewer import build_document_solid_meshes, document_bounds
from termin.csg.document_raycast import ray_plane_intersection, raycast_document
from termin.csg.document_tree_model import build_document_tree
from termin.csg.document_visual_model import PATH_SELECTED_COLOR, WALL_HEIGHT_COLOR, build_document_visual_model
from termin.csg.document_edit import (
    add_boolean_input,
    finish_draft_path,
    move_boolean_input,
    remove_boolean_input,
    set_contour_point,
    set_path_point,
    set_sketch_plane,
    set_wall_corner_offset,
    start_sketch_draft,
)
from termin.csg.procedural_document import CONTOUR_ROLE_HOLE, CONTOUR_ROLE_OUTER, ProceduralPlane
from termin.csg.sketch_point_interaction import pick_selected_sketch_point
from termin.csg.viewer_camera import OrbitCamera
from termin.geombase import Ray3, Vec3


def _square(size=1, origin=(0, 0, 0)):
    x, y, z = origin
    return [(x, y, z), (x + size, y, z), (x + size, y + size, z), (x, y + size, z)]


def _extrude_square(document, size=1, *, origin=(0, 0, 0), height=1, vector=None):
    contour = document.add_contour_from_points(_square(size, origin))
    assert contour is not None
    sketch_id = document.find_sketch_id_for_contour(contour.id)
    operation = document.add_extrude_operation_for_sketch(sketch_id, height=height, vector=vector)
    assert operation is not None
    return contour, operation


def _wall_path(document, points):
    path = document.add_path_on_plane_from_points(points, ProceduralPlane(), purpose="wall")
    assert path is not None
    return path


@pytest.fixture
def app():
    cad = CadApp()
    try:
        cad.build_ui()
        yield cad
    finally:
        cad.close()


def _operation_node(panel, operation, parent_id=""):
    node, = [
        key for key, source in panel._tree_nodes.items()
        if source.kind == "operation" and source.item_id == operation.id and source.parent_operation_id == parent_id
    ]
    assert panel._tree_selections[node] == ("operation", operation.id)
    assert panel._tree_nodes[node].is_boolean_input == bool(parent_id)
    return node


def test_native_primitives_and_extrude_are_importable_from_python():
    solid = make_box(2.0, 3.0, 4.0)

    assert solid.status == "No Error"
    assert not solid.is_empty
    assert solid.triangle_count == 12
    assert isclose(solid.volume, 24.0)

    profile = [
        (-2.0, -2.0),
        (2.0, -2.0),
        (2.0, 2.0),
        (-2.0, 2.0),
    ]
    hole = [
        (-0.5, -0.5),
        (0.5, -0.5),
        (0.5, 0.5),
        (-0.5, 0.5),
    ]
    extruded = extrude(profile, 2.0, holes=[hole])

    assert extruded.status == "No Error"
    assert not extruded.is_empty
    assert isclose(extruded.volume, 30.0)

    result_mesh = to_mesh3(extruded, "python-extrude")
    assert result_mesh.is_valid()
    assert result_mesh.has_normals()


def test_point2_reuses_canonical_vec2_binding_for_native_extrude():
    profile = [
        Point2(0.0, 0.0),
        Point2(2.0, 0.0),
        Point2(2.0, 3.0),
        Point2(0.0, 3.0),
    ]

    solid = extrude(profile, 4.0)

    assert solid.status == "No Error"
    assert isclose(solid.volume, 24.0)


def test_script_cad_layer_composes_profiles_and_solids():
    frame = (rect(4.0, 4.0) - circle(0.5, segments=32)).extrude(1.5)
    cut = box(1.0, 1.0, 4.0)
    result = frame - cut

    assert result.status == "No Error"
    assert not result.is_empty
    assert result.volume < frame.volume

    result_mesh = mesh(result, "cad-result", flat_shading=True)
    assert result_mesh.is_valid()
    assert result_mesh.has_normals()


def test_procedural_document_roundtrip_evaluates_extrude_operation():
    document = ProceduralMeshDocument()
    contour, operation = _extrude_square(document, size=2, height=3)
    assert operation.params["vector"] == [0.0, 0.0, 3.0]

    restored = ProceduralMeshDocument.from_dict(document.to_dict())
    result, = evaluate_document(restored)
    assert result.operation_id == operation.id
    assert result.contour_id == contour.id
    assert isclose(result.solid.volume, 12.0)
    assert result.point_transform((1.0, 1.0, 3.0)) == (1.0, 1.0, 3.0)


def test_extrude_requires_one_source_sketch_and_respects_explicit_outer_contours():
    doc = ProceduralMeshDocument()
    assert doc.add_extrude_operation() is None
    wall = [(0, 0, 0), (4, 0, 0), (4, 0, 3), (0, 0, 3)]
    window = [(1, 0, 1), (2, 0, 1), (2, 0, 2), (1, 0, 2)]
    outer = doc.add_contour_from_points(wall)
    sketch_id = doc.find_sketch_id_for_contour(outer.id)
    hole = doc.add_contour_to_sketch_from_points(
        sketch_id, window, role=CONTOUR_ROLE_HOLE, parent_contour_id=outer.id
    )
    extrude_op = doc.add_extrude_operation(height=2)
    assert extrude_op.params["source_sketch_id"] == sketch_id
    assert extrude_op.params["vector"] == [0, -2, 0]
    assert extrude_op.inputs == [outer.id]
    assert isclose(evaluate_document(doc)[0].solid.volume, 22.0)

    side = doc.add_contour_to_sketch_from_points(sketch_id, [(5, 0, 0), (6, 0, 0), (5, 0, 1)])
    other = doc.add_contour_from_points([(0, 0, 0), (4, 0, 0), (4, 1, 0)])
    before = doc.to_dict()
    for inputs in (None, [], ["missing"], [outer.id, other.id], [hole.id], [side.id, side.id]):
        assert doc.add_extrude_operation(contour_ids=inputs) is None
        assert doc.to_dict() == before
    operation = doc.add_extrude_operation(contour_ids=[side.id], vector=(1, 3, 0))
    assert operation.inputs == [side.id]
    assert operation.params["source_sketch_id"] == sketch_id
    assert operation.params["vector"] == [1, 3, 0]
    assert doc.add_extrude_operation_for_sketch(sketch_id).inputs == [outer.id, side.id]


def test_procedural_document_extrudes_along_oblique_and_downward_vectors():
    document = ProceduralMeshDocument()
    _extrude_square(document, vector=(0.5, 0.25, -2.0))

    result, = evaluate_document(document)
    points, _ = result.document_geometry("oblique-extrude")
    np.testing.assert_allclose(np.min(points, axis=0), [0, 0, -2], atol=1e-6)
    np.testing.assert_allclose(np.max(points, axis=0), [1.5, 1.25, 0], atol=1e-6)


def _extrude_frame(document, plane, vector):
    outer = document.add_contour_from_points(
        [plane.unproject(p) for p in [(0, 0), (4, 0), (4, 3), (0, 3)]]
    )
    sketch_id = document.find_sketch_id_for_contour(outer.id)
    hole = document.add_contour_to_sketch_from_points(
        sketch_id,
        [plane.unproject(p) for p in [(1, 1), (3, 1), (3, 2), (1, 2)]],
        role=CONTOUR_ROLE_HOLE,
        parent_contour_id=outer.id,
    )
    assert hole is not None
    return document.add_extrude_operation_for_sketch(sketch_id, vector=vector)


def _faces(mesh):
    vertices = np.asarray(mesh.vertices, dtype=np.float64).reshape(-1, 3)
    return vertices[np.asarray(mesh.triangles).reshape(-1, 3)]


def _signed_volume(faces):
    a, b, c = faces.transpose(1, 0, 2)
    return np.einsum("ij,ij->", a, np.cross(b, c)) / 6


@pytest.mark.parametrize("height", [0.25, -0.25])
@pytest.mark.parametrize("shear", [0.0, 0.5])
def test_extruded_frame_has_outward_caps_in_document_and_cad(height, shear):
    plane = ProceduralPlane(origin=(2, -3, 1), x_axis=(0.6, 0.8, 0), y_axis=(0, 0, 1))
    normal = np.array(plane.normal)
    vector = height * normal + shear * np.array(plane.x_axis)
    document = ProceduralMeshDocument()
    _extrude_frame(document, plane, tuple(vector))
    preview, = build_document_solid_meshes(document)
    runtime = document_to_mesh3(document)
    for surface in (runtime, preview):
        faces = _faces(surface)
        assert _signed_volume(faces) == pytest.approx(2.5, abs=1e-5)
        heights = (faces - plane.origin) @ normal
        for offset, direction in [(0, -np.sign(height)), (height, np.sign(height))]:
            cap = faces[np.isclose(heights, offset, atol=1e-6).all(axis=1)]
            assert len(cap) > 0
            a, b, c = cap.transpose(1, 0, 2)
            assert np.all((np.cross(b - a, c - a) @ normal) * direction > 0)

    a, b, c = _faces(runtime).transpose(1, 0, 2)
    face_normals = np.cross(b - a, c - a)
    face_normals /= np.linalg.norm(face_normals, axis=1, keepdims=True)
    vertex_normals = np.asarray(runtime.vertex_normals)[runtime.triangles]
    np.testing.assert_allclose(vertex_normals, np.repeat(face_normals[:, None, :], 3, axis=1), atol=1e-6)

    outside = np.sign(height) * normal
    target = np.array(plane.unproject((0.4, 0.6))) + vector
    hit = raycast_document(document, Ray3(Vec3(tuple(target + outside)), Vec3(tuple(-outside))))
    assert hit is not None
    np.testing.assert_allclose(hit.normal, outside, atol=1e-6)
    np.testing.assert_allclose(hit.vertices, _faces(runtime)[hit.triangle_index], atol=1e-6)


def test_opposite_extrusions_preserve_each_body_before_and_after_union():
    document = ProceduralMeshDocument()
    left = _extrude_frame(document, ProceduralPlane(y_axis=(0, 0, 1)), (0, -0.25, 0))
    right = _extrude_frame(document, ProceduralPlane(origin=(6, 0, 0), y_axis=(0, 0, 1)), (0, 0.25, 0))
    for combined in (False, True):
        if combined:
            assert document.add_boolean_operation("union", [left.id, right.id]) is not None
            solid, = evaluate_document(document)
            assert solid.solid.volume == pytest.approx(5.0)
        faces = _faces(document_to_mesh3(document))
        on_left = faces[:, :, 0].mean(axis=1) < 5
        assert _signed_volume(faces[on_left]) == pytest.approx(2.5)
        assert _signed_volume(faces[~on_left]) == pytest.approx(2.5)
        preview = build_document_solid_meshes(document)
        assert [_signed_volume(_faces(m)) for m in preview] == pytest.approx([5.0] if combined else [2.5, 2.5])


def test_procedural_document_extrudes_outer_contours_with_holes():
    document = ProceduralMeshDocument()
    outer = document.add_contour_from_points(_square(4))
    sketch_id = document.find_sketch_id_for_contour(outer.id)
    hole = document.add_contour_to_sketch_from_points(
        sketch_id, _square(2, (1, 1, 0)), role=CONTOUR_ROLE_HOLE, parent_contour_id=outer.id
    )
    assert hole is not None
    assert outer.role == CONTOUR_ROLE_OUTER
    assert hole.parent_contour_id == outer.id

    operation = document.add_extrude_operation_for_sketch(sketch_id, height=2.0)
    assert operation is not None
    assert operation.inputs == [outer.id]

    result, = evaluate_document(document)
    assert result.contour_id == outer.id
    assert result.solid.volume == pytest.approx(24.0, abs=1e-6)

    root, = build_document_tree(document)
    sketch_node, = root.children
    outer_node, = [node for node in sketch_node.children if node.item_id == outer.id]
    assert outer_node.text.startswith("[Outer]")
    hole_node, = outer_node.children
    assert hole_node.item_id == hole.id
    assert hole_node.text.startswith("[Hole]")


def test_procedural_document_preserves_open_paths_separately_from_contours():
    document = ProceduralMeshDocument()
    contour = document.add_contour_from_points(_square(3))
    sketch_id = document.find_sketch_id_for_contour(contour.id)
    points = [(0, 0, 0), (2, 0, 0), (2, 1, 0)]
    path = document.add_path_to_sketch_from_points(sketch_id, points, purpose="wall")
    assert document.find_sketch_id_for_path(path.id) == sketch_id
    assert document.add_extrude_operation_for_sketch(sketch_id) is None

    restored = ProceduralMeshDocument.from_dict(document.to_dict())
    assert restored.contour_count() == 1
    assert restored.path_count() == 1
    sketch, restored_path = restored.find_path_ref(path.id)
    assert sketch.id == sketch_id
    assert sketch.find_contour(contour.id) is not None
    assert restored_path.closed is False
    assert restored_path.purpose == "wall"
    assert sketch.path_points(restored_path) == points

    root, = build_document_tree(restored)
    node, = [child for child in root.children if child.kind == "path"]
    assert node.item_id == path.id
    assert node.text.startswith("[Path]")
    visual = build_document_visual_model(restored, selected_node_data=("path", path.id))
    selected, = [line for line in visual.polylines if line.color == PATH_SELECTED_COLOR]
    assert selected.closed is False
    assert selected.points == points


def test_finish_draft_path_requires_two_points_and_selects_path():
    document = ProceduralMeshDocument()
    draft = start_sketch_draft(plane=ProceduralPlane(), purpose="wall")
    draft.points = [(0.0, 0.0, 0.0)]

    failed = finish_draft_path(document, draft, purpose="wall")

    assert failed.success is False
    assert document.path_count() == 0

    draft.points.append((1.0, 0.0, 0.0))
    result = finish_draft_path(document, draft, purpose="wall")

    assert result.success is True
    assert result.selection is not None
    assert result.selection[0] == "path"
    assert result.path is not None
    assert result.path.closed is False
    assert document.path_count() == 1
    assert draft.points == []


def _wall_document(*, closed=False):
    document = ProceduralMeshDocument()
    if closed:
        source = document.add_contour_from_points(_square(2))
        sketch_id = document.find_sketch_id_for_contour(source.id)
    else:
        source = _wall_path(document, [(0, 0, 0), (2, 0, 0)])
        sketch_id = document.find_sketch_id_for_path(source.id)
    operation = document.add_wall_operation_for_sketch(sketch_id, height=3, thickness=0.5, alignment="center")
    assert operation is not None
    return document, source, operation


@pytest.mark.parametrize("closed, length", [(False, 2), (True, 8)], ids=["open-path", "closed-contour"])
def test_wall_volume_and_tree_follow_sketch_source(closed, length):
    document, source, operation = _wall_document(closed=closed)
    assert operation.kind == OPERATION_KIND_WALL
    assert operation.inputs == [source.id]

    result, = evaluate_document(document)
    assert result.operation_id == operation.id
    assert result.contour_id == source.id
    assert result.solid.volume == pytest.approx(length * 3 * 0.5, abs=1e-6)

    root, = build_document_tree(document)
    assert root.text.startswith("[Wall]")
    sketch, = root.children
    assert sketch.text.startswith("[Sketch]")
    assert sketch.item_id == operation.params["source_sketch_id"]


@pytest.mark.parametrize("closed", [False, True], ids=["open-path", "closed-contour"])
def test_wall_corner_edits_only_address_vertices_of_an_input_on_the_source_sketch(closed):
    document, source, wall = _wall_document(closed=closed)
    count = len(source.points)
    assert set_wall_corner_offset(document, wall.id, source.id, 0, 0.25)
    expected = {source.id: [0.25] + [0.0] * (count - 1)}
    assert wall.params["corner_height_offsets"] == expected
    for index in (-1, count):
        assert not set_wall_corner_offset(document, wall.id, source.id, index, 0.5)

    sketch_id = wall.params["source_sketch_id"]
    later_path = document.add_path_to_sketch_from_points(sketch_id, [(0, 0, 0), (0, 1, 0)])
    assert not set_wall_corner_offset(document, wall.id, later_path.id, 0, 0.5)

    # A stale input ID can resolve to a path on a different sketch.
    foreign_path = _wall_path(document, [(0, 0, 0), (0, 1, 0)])
    wall.inputs.append(foreign_path.id)
    assert not set_wall_corner_offset(document, wall.id, foreign_path.id, 0, 0.5)
    assert wall.params["corner_height_offsets"] == expected


def test_wall_corner_offsets_survive_roundtrip_and_move_height_handles():
    document, path, operation = _wall_document()
    assert not set_wall_corner_offset(document, operation.id, path.id, 0, -3.0)
    assert "corner_height_offsets" not in operation.params
    assert set_wall_corner_offset(document, operation.id, path.id, 1, 2.0)

    restored = ProceduralMeshDocument.from_dict(document.to_dict())
    restored_operation = restored.find_operation(operation.id)
    assert restored_operation.params["corner_height_offsets"][path.id] == [0.0, 2.0]

    result, = evaluate_document(restored)
    assert result.contour_id == path.id
    assert result.solid.volume == pytest.approx(4.0, abs=1e-6)

    visual = build_document_visual_model(restored, selected_node_data=("operation", operation.id))
    handles = [point.point for point in visual.points if point.color == WALL_HEIGHT_COLOR]
    assert sorted(handles) == [(0, 0, 3), (2, 0, 5)]


def test_wall_selection_highlights_and_picks_the_source_path():
    document, path, operation = _wall_document()
    selection = ("operation", operation.id)
    visual = build_document_visual_model(document, selected_node_data=selection)
    selected, = [line for line in visual.polylines if line.color == PATH_SELECTED_COLOR]
    assert selected.closed is False
    assert selected.points == [(0, 0, 0), (2, 0, 0)]

    drag = pick_selected_sketch_point(
        document, selection, lambda point: (point[0] * 100.0, point[1] * 100.0), 200.0, 0.0
    )
    assert drag is not None
    assert drag.kind == "path"
    assert drag.item_id == path.id
    assert drag.point_index == 1


def test_procedural_document_evaluates_primitive_operations_and_booleans():
    document = ProceduralMeshDocument()
    box_operation = document.add_primitive_operation(
        "box",
        {
            "size": [4.0, 4.0, 2.0],
            "center": [0.0, 0.0, 0.0],
        },
    )
    cylinder_operation = document.add_primitive_operation(
        "cylinder",
        {
            "radius": 0.5,
            "height": 4.0,
            "center": [0.0, 0.0, 0.0],
            "rotation": [0.0, 90.0, 0.0],
            "circular_segments": 32,
        },
    )
    assert box_operation is not None
    assert cylinder_operation is not None

    subtract = document.add_boolean_operation("subtract", [box_operation.id, cylinder_operation.id])
    assert subtract is not None

    result, = evaluate_document(document)
    assert result.operation_id == subtract.id
    # Rotating the cutter makes the bore 4 units long. Its cross-section is a regular 32-gon.
    area = 32 * 0.5**2 * np.sin(2 * np.pi / 32) / 2
    assert result.solid.volume == pytest.approx(32 - 4 * area, abs=1e-6)

    root, = build_document_tree(document)
    assert root.item_id == subtract.id
    assert root.text.startswith("[Subtract]")
    assert root.accepts_drop_inside is True
    assert root.is_boolean_input is False
    assert [node.item_id for node in root.children] == subtract.inputs
    for index, (role, label) in enumerate([("[Base]", "[Box]"), ("[Cut]", "[Cylinder]")]):
        node = root.children[index]
        assert node.text.startswith(f"{role} {label}")
        assert node.input_role == role
        assert node.input_index == index
        assert node.parent_operation_id == subtract.id
        assert node.is_boolean_input is True
        assert node.accepts_drop_above_below is True


def test_operation_specs_drive_primitive_defaults_and_button_order():
    primitive_labels = [spec.label for spec in ordered_primitive_specs()]
    boolean_labels = [spec.label for spec in ordered_boolean_operation_specs()]
    assert primitive_labels == ["Box", "Sphere", "Cylinder", "Cone"]
    assert boolean_labels == ["Union", "Subtract", "Intersect"]

    box_spec = primitive_spec("box")
    wall_spec = operation_spec("wall")
    subtract_spec = operation_spec("subtract")
    assert box_spec is not None
    assert wall_spec is not None
    assert subtract_spec is not None
    assert [param.key for param in box_spec.param_schema] == [
        "size",
        "centered",
        "center",
        "rotation",
    ]
    assert subtract_spec.input_policy == "base_then_cutters"
    assert wall_spec.input_policy == "sketch_wall_sources"

    document = ProceduralMeshDocument()
    first = document.add_primitive_operation("box")
    second = document.add_primitive_operation("box")
    assert first is not None
    assert second is not None
    assert first.params["size"] == [1.0, 1.0, 1.0]
    assert first.params["center"] == [0.0, 0.0, 0.0]

    first.params["size"][0] = 7.0
    assert second.params["size"] == [1.0, 1.0, 1.0]


def test_cad_viewer_handles_empty_boolean_result_bounds():
    document = ProceduralMeshDocument()
    first = document.add_primitive_operation("box")
    second = document.add_primitive_operation("box")
    assert first is not None
    assert second is not None
    operation = document.add_boolean_operation("subtract", [first.id, second.id])
    assert operation is not None

    evaluated = evaluate_document(document)
    assert len(evaluated) == 1
    assert evaluated[0].solid.is_empty
    assert build_document_solid_meshes(document) == []

    lo, hi = document_bounds(document)
    assert tuple(float(v) for v in lo) == (-1.0, -1.0, -1.0)
    assert tuple(float(v) for v in hi) == (1.0, 1.0, 1.0)


def test_operation_transform_moves_extrude_and_boolean_results_after_evaluation():
    document = ProceduralMeshDocument()
    _, extrude_operation = _extrude_square(document, size=2)
    extrude_operation.params["center"] = [5.0, 0.0, 0.0]

    evaluated = evaluate_document(document)
    assert len(evaluated) == 1
    assert evaluated[0].point_transform((0.0, 0.0, 0.0)) == (5.0, 0.0, 0.0)
    assert isclose(evaluated[0].solid.volume, 4.0, abs_tol=1.0e-6)

    box_operation = document.add_primitive_operation("box", {"size": [1.0, 1.0, 1.0]})
    assert box_operation is not None
    subtract_operation = document.add_boolean_operation("subtract", [extrude_operation.id, box_operation.id])
    assert subtract_operation is not None
    subtract_operation.params["center"] = [10.0, 0.0, 0.0]

    evaluated = evaluate_document(document)
    assert len(evaluated) == 1
    mesh = to_mesh3(evaluated[0].solid, "moved-subtract")
    xs = [float(vertex[0]) for vertex in mesh.vertices]
    assert min(xs) > 9.0


def test_document_mesh_converts_evaluated_root_solids_to_runtime_meshes():
    document = ProceduralMeshDocument()
    first = document.add_primitive_operation(
        "box",
        {
            "size": [2.0, 2.0, 2.0],
            "center": [-2.0, 0.0, 0.0],
            "rotation": [0.0, 0.0, 45.0],
        },
    )
    second = document.add_primitive_operation(
        "sphere",
        {
            "radius": 0.5,
            "center": [2.0, 0.0, 0.0],
            "circular_segments": 16,
        },
    )
    assert first is not None
    assert second is not None

    mesh3 = document_to_mesh3(document, "combined-csg")
    assert mesh3 is not None
    assert mesh3.is_valid()
    assert mesh3.has_normals()
    assert mesh3.vertex_count > 0
    assert mesh3.triangle_count > 0

    xs = [float(vertex[0]) for vertex in mesh3.vertices]
    assert min(xs) < -2.0
    assert max(xs) > 2.0

    tc_mesh = document_to_tc_mesh(document, "combined-csg")
    assert tc_mesh is not None
    assert tc_mesh.is_valid
    assert tc_mesh.vertex_count == mesh3.vertex_count
    assert tc_mesh.triangle_count == mesh3.triangle_count


@pytest.mark.parametrize("kind, volume", [("union", 12), ("subtract", 3), ("intersect", 1)])
def test_boolean_operation_is_the_only_root_and_preserves_operand_order(kind, volume):
    # The two prisms have volumes 4 and 9 with a 0.5 × 2 overlap.
    document = ProceduralMeshDocument()
    _, first = _extrude_square(document, size=2)
    _, second = _extrude_square(document, size=3, origin=(1.5, 0, 0))
    operation = document.add_boolean_operation(kind, [first.id, second.id])

    result, = evaluate_document(document)
    assert result.operation_id == operation.id
    assert result.solid.volume == pytest.approx(volume, abs=1e-6)

    root, = build_document_tree(document)
    assert root.kind == "operation"
    assert root.item_id == operation.id
    assert root.text.startswith(f"[{kind.title()}]")
    assert [node.item_id for node in root.children] == [first.id, second.id]


def test_procedural_document_boolean_can_consume_later_operation_input():
    document = ProceduralMeshDocument()
    base = document.add_primitive_operation("box", {"size": [4.0, 4.0, 4.0]})
    first_cut = document.add_primitive_operation("box", {"size": [1.0, 1.0, 1.0], "center": [-1.0, 0.0, 0.0]})
    assert base is not None
    assert first_cut is not None
    subtract_op = document.add_boolean_operation("subtract", [base.id, first_cut.id])
    assert subtract_op is not None
    later_cut = document.add_primitive_operation("box", {"size": [1.0, 1.0, 1.0], "center": [1.0, 0.0, 0.0]})
    assert later_cut is not None

    assert add_boolean_input(document, subtract_op.id, later_cut.id)
    assert subtract_op.inputs == [base.id, first_cut.id, later_cut.id]

    evaluated = evaluate_document(document)
    assert len(evaluated) == 1
    assert evaluated[0].operation_id == subtract_op.id
    assert isclose(evaluated[0].solid.volume, 62.0, abs_tol=1.0e-6)


def test_document_edit_adds_reorders_and_removes_boolean_inputs():
    document = ProceduralMeshDocument()
    first = document.add_primitive_operation("box")
    second = document.add_primitive_operation("sphere")
    third = document.add_primitive_operation("cylinder")
    fourth = document.add_primitive_operation("cone")
    assert first is not None
    assert second is not None
    assert third is not None
    assert fourth is not None
    operation = document.add_boolean_operation("subtract", [first.id, second.id])
    assert operation is not None

    assert add_boolean_input(document, operation.id, third.id)
    assert operation.inputs == [first.id, second.id, third.id]
    assert not add_boolean_input(document, operation.id, third.id)

    assert move_boolean_input(document, operation.id, operation.id, third.id, 1)
    assert operation.inputs == [first.id, third.id, second.id]

    assert add_boolean_input(document, operation.id, fourth.id, 0)
    assert operation.inputs == [fourth.id, first.id, third.id, second.id]

    assert remove_boolean_input(document, operation.id, third.id)
    assert operation.inputs == [fourth.id, first.id, second.id]


def test_document_edit_rejects_boolean_input_cycles_and_invalid_removal():
    document = ProceduralMeshDocument()
    first = document.add_primitive_operation("box")
    second = document.add_primitive_operation("sphere")
    third = document.add_primitive_operation("cylinder")
    assert first is not None
    assert second is not None
    assert third is not None
    inner = document.add_boolean_operation("union", [first.id, second.id])
    outer = document.add_boolean_operation("subtract", [inner.id, third.id])
    assert inner is not None
    assert outer is not None

    assert not add_boolean_input(document, inner.id, outer.id)
    assert inner.inputs == [first.id, second.id]
    assert not remove_boolean_input(document, inner.id, first.id)
    assert inner.inputs == [first.id, second.id]


def test_csg_editor_controller_owns_selection_and_boolean_input_workflow():
    controller = CsgEditorController()

    assert controller.add_primitive("box").success
    first_id = controller.selection[1]
    assert controller.add_primitive("sphere").success
    second_id = controller.selection[1]

    boolean_result = controller.add_boolean_operation("subtract")
    assert boolean_result.success
    assert boolean_result.fit_camera
    subtract_id = controller.selection[1]
    subtract_op = controller.document.find_operation(subtract_id)
    assert subtract_op is not None
    assert subtract_op.inputs == [first_id, second_id]

    assert controller.add_primitive("cylinder").success
    third_id = controller.selection[1]
    add_input_result = controller.add_boolean_input(subtract_id, third_id)
    assert add_input_result.success
    assert controller.selection == ("operation", third_id)
    assert subtract_op.inputs == [first_id, second_id, third_id]

    move_result = controller.move_boolean_input(subtract_id, subtract_id, third_id, 1)
    assert move_result.success
    assert subtract_op.inputs == [first_id, third_id, second_id]
    assert len(evaluate_document(controller.document)) == 1


def test_procedural_document_subtracts_downward_extrude_as_cutting_tool():
    document = ProceduralMeshDocument()
    _, base_op = _extrude_square(document, size=2, origin=(-1, -1, 0))
    cutter = document.add_contour_on_plane_from_points(
        _square(0.8, (-0.4, -0.4, 1)), ProceduralPlane(origin=(0.0, 0.0, 1.0))
    )
    assert cutter is not None
    cutter_op = document.add_extrude_operation_for_sketch(
        document.find_sketch_id_for_contour(cutter.id),
        vector=(0.0, 0.0, -0.5),
    )
    assert cutter_op is not None
    subtract_op = document.add_boolean_operation("subtract", [base_op.id, cutter_op.id])
    assert subtract_op is not None

    evaluated = evaluate_document(document)
    assert len(evaluated) == 1
    assert isclose(evaluated[0].solid.volume, 3.68, abs_tol=1.0e-6)


def test_set_sketch_plane_updates_contour_document_space_points():
    document = ProceduralMeshDocument()
    contour = document.add_contour_from_points(_square())
    sketch_id = document.find_sketch_id_for_contour(contour.id)

    assert set_sketch_plane(
        document,
        sketch_id,
        ProceduralPlane(
            origin=(0.0, 0.0, 2.0),
            x_axis=(0.0, 1.0, 0.0),
            y_axis=(1.0, 0.0, 0.0),
        ),
    )
    sketch = document.find_sketch(sketch_id)
    assert sketch is not None
    assert sketch.contour_points(contour) == [(0, 0, 2), (0, 1, 2), (1, 1, 2), (1, 0, 2)]


@pytest.mark.parametrize("kind, edit", [("contour", set_contour_point), ("path", set_path_point)])
def test_edit_sketch_point_uses_local_coordinates_and_checks_indices(kind, edit):
    document = ProceduralMeshDocument()
    points = _square()
    source = document.add_contour_from_points(points) if kind == "contour" else _wall_path(document, points[:3])
    assert edit(document, source.id, 2, (2.0, 1.5))
    assert source.points[2] == (2.0, 1.5)
    before = source.points.copy()
    assert not edit(document, source.id, 99, (0.0, 0.0))
    assert not edit(document, "missing", 0, (0.0, 0.0))
    assert source.points == before


def test_document_raycast_uses_evaluated_solids_in_document_space():
    document = ProceduralMeshDocument()
    contour, operation = _extrude_square(document, size=2, origin=(-1, -1, 0), height=2)

    hit = raycast_document(
        document,
        Ray3(Vec3(0.0, 0.0, 5.0), Vec3(0.0, 0.0, -1.0)),
    )

    assert hit is not None
    assert hit.operation_id == operation.id
    assert hit.contour_id == contour.id
    assert hit.point == pytest.approx((0, 0, 2), abs=1e-6)
    assert isclose(hit.distance, 3.0, abs_tol=1.0e-6)
    assert hit.normal == (0.0, 0.0, 1.0)


def test_ray_plane_intersection_reports_parallel_and_behind_rays():
    plane = ProceduralPlane()

    assert ray_plane_intersection(Ray3(Vec3(0.0, 0.0, 1.0), Vec3.unit_x()), plane) is None
    assert ray_plane_intersection(Ray3(Vec3(0.0, 0.0, 1.0), Vec3.unit_z()), plane) is None

    point = ray_plane_intersection(
        Ray3(Vec3(0.0, 0.0, 1.0), Vec3(0.0, 0.0, -2.0)),
        plane,
    )
    assert point == (0.0, 0.0, 0.0)


def test_document_picking_rejects_degenerate_ray_without_axis_fallback():
    document = ProceduralMeshDocument()
    _extrude_square(document, size=2, origin=(-1, -1, 0), height=2)

    ray = Ray3(Vec3(0.0, 0.0, -1.0), Vec3.unit_z())
    ray.direction = Vec3.zero()

    assert raycast_document(document, ray) is None
    assert ray_plane_intersection(ray, ProceduralPlane()) is None


def test_cad_state_roundtrip_preserves_document_camera_and_selection(tmp_path):
    document = ProceduralMeshDocument()
    _, operation = _extrude_square(document, height=2)

    camera = OrbitCamera()
    camera.target = Vec3(3.0, 4.0, 5.0)
    camera.distance = 12.0
    camera.yaw = 0.25
    camera.pitch = 0.5

    saved_path = save_cad_state(
        tmp_path / "shape",
        CadState.from_app_state(document, camera, ("operation", operation.id)),
    )
    restored = load_cad_state(saved_path)

    assert saved_path.name == "shape.tcsg.json"
    assert restored.document.contour_count() == 1
    assert restored.selection == ("operation", operation.id)
    assert tuple(restored.camera.target) == (3.0, 4.0, 5.0)
    assert isclose(restored.camera.distance, 12.0)
    assert isclose(restored.camera.yaw, 0.25, abs_tol=1.0e-6)
    assert isclose(restored.camera.pitch, 0.5, abs_tol=1.0e-6)


def test_orbit_camera_pan_gesture_keeps_initial_grabbed_point():
    camera = OrbitCamera()
    grabbed = Vec3(camera.target.x, camera.target.y, camera.target.z)
    gesture = camera.begin_pan(400.0, 300.0, 800, 600)

    assert gesture is not None
    assert camera.pan_to(gesture, 525.0, 360.0)
    projected = camera.project_world_to_screen(grabbed, 800, 600)

    assert projected is not None
    assert isclose(projected[0], 525.0, abs_tol=1.0e-8)
    assert isclose(projected[1], 360.0, abs_tol=1.0e-8)


def test_orbit_camera_screen_ray_keeps_canonical_ray_value():
    camera = OrbitCamera()

    ray = camera.screen_ray(400.0, 300.0, 800, 600)

    assert isinstance(ray, Ray3)
    assert isclose(ray.direction.norm(), 1.0)


def test_orbit_camera_world_projection_uses_checked_semantic_result():
    camera = OrbitCamera()

    projected = camera.project_world_to_screen(camera.target, 800, 600)

    assert projected is not None
    assert isclose(projected[0], 400.0, abs_tol=1.0e-8)
    assert isclose(projected[1], 300.0, abs_tol=1.0e-8)
    assert camera.project_world_to_screen(camera.target, 0, 600) is None


def test_native_cad_file_dialogs_save_and_open_state(app, tmp_path):
    app.last_directory = tmp_path
    assert app.add_primitive("box")
    saved_operation_id = app.document.operations[0].id

    app.save_state_as_dialog()
    assert len(app._dialogs) == 1
    save_dialog = next(iter(app._dialogs.values()))
    save_dialog.model.file_name = "roundtrip.tcsg.json"
    assert save_dialog.activate("accept")
    saved_path = tmp_path / "roundtrip.tcsg.json"
    assert saved_path.is_file()
    assert app._dialogs == {}

    assert app.clear_document()
    assert app.document.operations == []
    app.open_state_dialog()
    assert len(app._dialogs) == 1
    open_dialog = next(iter(app._dialogs.values()))
    file_index = next(
        index for index, entry in enumerate(open_dialog.model.entries) if entry.name == saved_path.name
    )
    assert open_dialog.model.select(file_index)
    assert open_dialog.activate("accept")

    assert app._dialogs == {}
    assert len(app.document.operations) == 1
    assert app.document.operations[0].id == saved_operation_id
    assert app.current_path == saved_path


def test_native_csg_panel_updates_extrude_vector_through_shared_model(app):
    _, operation = _extrude_square(app.document)

    assert app.model.select_node(("operation", operation.id)) is True
    assert app.editor_panel.param_host.visible is True
    assert app.model.set_extrude_vector(operation.id, (0.25, 0.0, -2.0)) is True

    assert operation.params["vector"] == [0.25, 0.0, -2.0]
    assert app.editor_panel.selection_label.text.startswith("Selection: operation")


def test_native_csg_panel_updates_boolean_transform_through_shared_model(app):
    first = app.document.add_primitive_operation("box", {"size": [2.0, 2.0, 2.0]})
    second = app.document.add_primitive_operation("sphere", {"radius": 0.75})
    assert first is not None
    assert second is not None
    operation = app.document.add_boolean_operation("subtract", [first.id, second.id])
    assert operation is not None

    assert app.model.select_node(("operation", operation.id)) is True
    assert app.editor_panel.param_host.visible is True
    assert app.model.set_operation_transform(operation.id, (3, 0, 0), (0, 0, 45))

    assert operation.params["center"] == [3.0, 0.0, 0.0]
    assert operation.params["rotation"] == [0.0, 0.0, 45.0]


def test_cad_app_tree_drop_adds_and_reorders_boolean_inputs(app):
    first = app.document.add_primitive_operation("box")
    second = app.document.add_primitive_operation("sphere")
    assert first is not None
    assert second is not None
    operation = app.document.add_boolean_operation("subtract", [first.id, second.id])
    assert operation is not None
    third = app.document.add_primitive_operation("cylinder")
    assert third is not None
    app.editor_panel.refresh()

    panel = app.editor_panel
    subtract_node = _operation_node(panel, operation)
    third_root_node = _operation_node(panel, third)
    panel.drop_node(third_root_node, subtract_node, TreeDropPosition.Inside)
    assert operation.inputs == [first.id, second.id, third.id]
    assert len(evaluate_document(app.document)) == 1

    second_node = _operation_node(panel, second, operation.id)
    third_node = _operation_node(panel, third, operation.id)
    panel.drop_node(third_node, second_node, TreeDropPosition.Before)
    assert operation.inputs == [first.id, third.id, second.id]
    root, = build_document_tree(app.document)
    assert [child.item_id for child in root.children] == operation.inputs
    assert [child.input_role for child in root.children] == ["[Base]", "[Cut]", "[Cut]"]


def test_native_csg_panel_edits_sketch_plane_and_contour_through_shared_model(app):
    contour = app.document.add_contour_from_points(_square())
    sketch, _ = app.document.find_contour_ref(contour.id)
    assert app.model.select_node(("plane", sketch.id))
    assert app.editor_panel.param_host.visible is True
    assert app.model.set_sketch_plane(sketch.id, ProceduralPlane(origin=(0.0, 0.0, 2.5)))
    assert sketch.plane.origin == (0.0, 0.0, 2.5)

    assert app.model.select_node(("contour", contour.id))
    assert app.editor_panel.param_host.visible is True
    assert app.model.set_contour_point(contour.id, 2, (1.75, 1.25))
    assert contour.points[2] == (1.75, 1.25)
    assert sketch.contour_points(contour)[2] == (1.75, 1.25, 2.5)


@pytest.mark.parametrize("kind", ["contour", "path"])
def test_cad_app_drags_selected_sketch_point_in_viewport_without_drawing(app, kind):
    if kind == "contour":
        source = app.document.add_contour_from_points(_square())
        sketch, _ = app.document.find_contour_ref(source.id)
    else:
        source = _wall_path(app.document, _square()[:3])
        sketch, _ = app.document.find_path_ref(source.id)
        wall = app.document.add_wall_operation_for_sketch(sketch.id, height=2, thickness=0.5)
        assert wall is not None

    assert app.model.select_node((kind, source.id))
    app.mode = "draw_sketch"
    width, height = 800, 600
    app.surface.resize(width, height)
    target = (1.5, 1.25)
    start_screen = app.camera.project_world_to_screen(Vec3(sketch.plane.unproject(source.points[2])), width, height)
    target_screen = app.camera.project_world_to_screen(Vec3(sketch.plane.unproject(target)), width, height)
    assert start_screen is not None
    assert target_screen is not None

    assert app.surface.dispatch_pointer_button(*start_screen, int(MouseButton.LEFT), int(Action.PRESS), 0, 1)
    assert app.draft.points == []
    assert app.surface.dispatch_pointer_move(*target_screen)
    assert app.surface.dispatch_pointer_button(*target_screen, int(MouseButton.LEFT), int(Action.RELEASE), 0, 1)
    assert source.points[2] == pytest.approx(target, abs=1e-3)
    assert app.draft.points == []
    assert app.editor_panel.param_host.visible is True
    if kind == "path":
        result, = evaluate_document(app.document)
        assert result.operation_id == wall.id
        length = 1 + np.hypot(target[0] - 1, target[1])
        assert result.solid.volume == pytest.approx(length * 2 * 0.5, abs=1e-3)


def test_cad_app_draw_sketch_surface_click_uses_controller_draft_state(app):
    app.start_draw_sketch()
    app.surface.resize(800, 600)
    revision = app.preview_revision

    assert app.surface.dispatch_pointer_button(400.0, 300.0, int(MouseButton.LEFT), int(Action.PRESS), 0, 1) is True

    assert app.mode == "draw_sketch"
    assert len(app.draft.points) == 1
    assert app.preview_revision > revision


def test_standalone_csg_model_close_contour_leaves_draw_sketch_mode():
    model = StandaloneCsgModel(lambda: None)
    model.start_draw_sketch()
    model.controller.draft.plane = ProceduralPlane()
    model.controller.draft.points = _square()[:3]

    model.close_contour()

    assert model.controller.mode == "idle"
    assert model.controller.draft.points == []
    assert model.controller.document.contour_count() == 1


def test_standalone_csg_model_add_wall_path_action_finishes_open_path():
    model = StandaloneCsgModel(lambda: None)
    contour = model.controller.document.add_contour_from_points(_square(2)[:3])
    sketch_id = model.controller.document.find_sketch_id_for_contour(contour.id)
    model.select_node(("sketch", sketch_id))
    model.start_add_wall_path()

    assert model.controller.mode == "draw_sketch"
    assert model.controller.draft.sketch_id == sketch_id
    assert model.controller.draft.purpose == "wall"

    model.controller.draft.points = [
        (0.0, 0.0, 0.0),
        (1.0, 0.0, 0.0),
    ]
    model.finish_wall_path()

    assert model.controller.mode == "idle"
    assert model.controller.selection is not None
    assert model.controller.selection[0] == "path"
    assert model.controller.document.path_count() == 1
    path_ref = model.controller.document.find_path_ref(model.controller.selection[1])
    assert path_ref is not None
    assert path_ref[1].closed is False


def test_standalone_csg_model_wall_action_and_params_update_operation():
    model = StandaloneCsgModel(lambda: None)
    path = _wall_path(model.controller.document, [(0, 0, 0), (2, 0, 0)])
    sketch_id = model.controller.document.find_sketch_id_for_path(path.id)

    model.select_node(("sketch", sketch_id))
    model.wall_selected()

    assert model.controller.selection is not None
    assert model.controller.selection[0] == "operation"
    operation = model.controller.document.find_operation(model.controller.selection[1])
    assert operation is not None
    assert operation.kind == OPERATION_KIND_WALL
    assert operation.params["source_sketch_id"] == sketch_id
    assert operation.inputs == [path.id]

    assert model.set_wall_params(operation.id, 2.5, 0.4, "left") is True

    assert operation.params["height"] == 2.5
    assert operation.params["thickness"] == 0.4
    assert operation.params["alignment"] == "left"
    evaluated = evaluate_document(model.controller.document)
    assert len(evaluated) == 1
    assert isclose(evaluated[0].solid.volume, 2.0, abs_tol=1.0e-6)


def test_standalone_csg_model_add_hole_action_closes_contour_inside_selected_outer():
    model = StandaloneCsgModel(lambda: None)
    outer = model.controller.document.add_contour_from_points(_square(4))
    sketch_id = model.controller.document.find_sketch_id_for_contour(outer.id)
    model.select_node(("contour", outer.id))
    model.start_add_hole_contour()
    assert model.controller.mode == "draw_sketch"
    assert model.controller.draft.sketch_id == sketch_id
    assert model.controller.draft.contour_role == CONTOUR_ROLE_HOLE
    assert model.controller.draft.parent_contour_id == outer.id

    model.controller.draft.points = _square(2, (1, 1, 0))[:3]
    model.close_contour()

    assert model.controller.mode == "idle"
    assert model.controller.selection is not None
    assert model.controller.selection[0] == "contour"
    contour_ref = model.controller.document.find_contour_ref(model.controller.selection[1])
    assert contour_ref is not None
    _sketch, hole = contour_ref
    assert hole.role == CONTOUR_ROLE_HOLE
    assert hole.parent_contour_id == outer.id


def test_native_csg_panel_updates_primitive_operation_params_through_shared_model(app):
    assert app.model.add_primitive("box") is True
    assert app.controller.selection is not None
    operation = app.document.find_operation(app.controller.selection[1])
    assert operation is not None
    assert operation.kind == "primitive"
    assert app.editor_panel.param_host.visible is True

    params = {"size": [2.5, 1.0, 1.0], "center": [0.0, 0.0, 1.25]}
    assert app.model.set_primitive_params(operation.id, params)
    assert operation.params["size"] == [2.5, 1.0, 1.0]
    assert operation.params["center"] == [0.0, 0.0, 1.25]
    evaluated = evaluate_document(app.document)
    assert len(evaluated) == 1
    assert isclose(evaluated[0].solid.volume, 2.5, abs_tol=1.0e-6)


def test_standalone_csg_model_wireframe_toggle_updates_preview_state():
    model = StandaloneCsgModel(lambda: None)
    assert model.show_wireframe is True
    assert model.preview_revision == 0

    model.set_wireframe_visible(False)

    assert model.show_wireframe is False
    assert model.preview_revision == 1
    assert model.dirty is True


def test_cad_viewer_builds_auxiliary_geometry_for_immediate_renderer():
    from termin.csg.cad_viewer import build_document_immediate_geometry, build_reference_geometry

    reference = build_reference_geometry()
    assert len(reference.lines) == 43
    assert all(line.depth_test for line in reference.lines)
    for start, end, color in [
        ((-10, 0, 0), (10, 0, 0), (0.92, 0.18, 0.18, 1.0)),
        ((0, -10, 0), (0, 10, 0), (0.18, 0.82, 0.22, 1.0)),
    ]:
        assert [line.color for line in reference.lines if line.start == start and line.end == end] == [color]

    document = ProceduralMeshDocument()
    _, operation = _extrude_square(document)
    geometry = build_document_immediate_geometry(document, None, ("operation", operation.id))
    vertices: list[tuple[float, float, float]] = []
    geometry.collect_vertices(vertices)

    assert geometry.lines
    assert vertices
    assert all(line.color == (0.85, 1.0, 1.0, 1.0) for line in geometry.lines)

    without_wireframe = build_document_immediate_geometry(
        document,
        None,
        ("operation", operation.id),
        show_wireframe=False,
    )
    assert without_wireframe.lines == []

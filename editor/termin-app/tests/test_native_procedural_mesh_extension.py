from unittest.mock import Mock

import pytest

from termin.csg.procedural_document import ProceduralPlane
from termin.editor._editor_native import EditorEntityClickEvent, ViewportPointerEvent
from termin.editor_core.procedural_mesh_editor_extension import ProceduralMeshExtensionModel
from termin.editor_core.viewport_geometry_controller import ViewportGeometryController
from termin.editor_native.metrics import EDITOR_UI_METRICS
from termin.editor_native.procedural_mesh_extension import project_native_procedural_mesh_extension
from termin.geombase import Affine3d, Basis3d, Quat, Ray3, SrgbColor, Vec2f, Vec3
from termin.gui_native import EventResult, PointerEvent, PointerEventType, Rect
from termin.mesh.components import MeshComponent, ProceduralMeshComponent
from termin.render_components import CameraComponent


@pytest.fixture
def model(scene, extension_context):
    entity = scene.create_entity("Shape")
    entity.add_component(ProceduralMeshComponent())
    extension = ProceduralMeshExtensionModel()
    extension.attach(extension_context, entity, entity.get_tc_component("ProceduralMeshComponent"))
    yield extension
    extension.detach()


@pytest.fixture
def panel(model, text_document, request):
    presentation = project_native_procedural_mesh_extension(model, text_document)
    request.addfinalizer(presentation.close)
    root = presentation.right_panel
    root.layout(Rect(0, 0, 340, 1050))
    return root


@pytest.fixture
def contour(model):
    return model.component.document.add_contour_on_plane_from_points(
        [(0, 0, 0), (1, 0, 0), (1, 1, 0)], ProceduralPlane(),
    )


def _widget(root, name):
    pending = [root]
    while pending:
        widget = pending.pop()
        if widget.debug_name == f"native-procedural-{name}":
            return widget
        pending.extend(widget.children)
    pytest.fail(f"Missing procedural mesh control: {name}")


def _pointer_down(widget, x, y):
    bounds = widget.bounds_in_document
    event = PointerEvent()
    event.type = PointerEventType.Down
    event.x, event.y = bounds.x + x, bounds.y + y
    assert widget.dispatch_pointer_event(event) == EventResult.Handled


def _increment(panel, name):
    # Every edit rebuilds the parameter controls.
    panel.layout(panel.bounds)
    widget = _widget(panel, f"param-{name}")
    _pointer_down(widget, widget.bounds.width - 5, widget.bounds.height * 0.25)


def test_native_procedural_mesh_projector_mutates_shared_document_and_state(
    model, panel, extension_context, click_widget,
):
    assert panel.stable_id == "editor.inspector.extension.procedural-mesh"
    assert panel.children[0].bounds.x == EDITOR_UI_METRICS.embedded_panel_padding
    assert _widget(panel, "title").bounds.height == EDITOR_UI_METRICS.section_row
    for name in ("tool-row", "primitive-row", "operation-row", "action-row"):
        assert _widget(panel, name).bounds.height == EDITOR_UI_METRICS.compact_row

    component = model.component
    summary = _widget(panel, "summary")
    status = _widget(panel, "status")
    click_widget(_widget(panel, "primitive-box"))
    assert component.document is model.controller.document
    operation, = component.document.operations
    assert model.snapshot.selection == ("operation", operation.id)
    assert "operations=1" in summary.name
    assert _widget(panel, "selection").name.startswith("Selection: operation ")
    assert status.name == "Status: Box added"
    extension_context.request_render.assert_called()
    output = component.entity.get_component(MeshComponent)
    assert output.mesh_is_generated and output.mesh.is_valid

    _increment(panel, "size-x")
    assert operation.params["size"] == pytest.approx([1.1, 1.0, 1.0])
    vertices = output.mesh.vertices
    assert vertices.max(axis=0) - vertices.min(axis=0) == pytest.approx((1.1, 1, 1))
    assert status.name == "Status: Parameters updated"

    click_widget(_widget(panel, "primitive-sphere"))
    click_widget(_widget(panel, "boolean-subtract"))
    box, sphere, subtract = component.document.operations
    assert subtract.kind == "subtract" and subtract.inputs == [box.id, sphere.id]
    assert model.snapshot.selection == ("operation", subtract.id)
    _pointer_down(_widget(panel, "document-tree"), 60, 34)
    assert model.snapshot.selection == ("operation", operation.id)

    click_widget(_widget(panel, "clear"))
    assert component.document.operations == []
    assert "operations=0" in summary.name
    assert not output.mesh.is_valid


def test_procedural_mesh_model_rejects_commands_without_component_cleanly():
    assert not ProceduralMeshExtensionModel().ensure_component_document()


def test_procedural_viewport_overlay_preserves_downward_extrusion_winding(model, extension_context, monkeypatch):
    from termin.render import ImmediateRenderer

    renderer = Mock(spec=ImmediateRenderer)
    monkeypatch.setattr(ImmediateRenderer, "instance", lambda: renderer)
    document = model.component.document
    contour = document.add_contour_from_points([(0, 0, 1), (2, 0, 1), (2, 1, 1), (0, 1, 1)])
    sketch = document.find_sketch_id_for_contour(contour.id)
    operation = document.add_extrude_operation_for_sketch(sketch, vector=(0, 0, -0.5))

    for selection, fill_alpha in [(None, 0.20), (("operation", operation.id), 0.32)]:
        assert model.select_node(selection)
        renderer.reset_mock()
        assert extension_context.draw_viewport_overlays()
        triangles = [call.args for call in renderer.triangle.call_args_list]
        assert sum(a.dot(b.cross(c)) for a, b, c, *_ in triangles) / 6 == pytest.approx(1.0)
        for _, _, _, fill, _ in triangles:
            assert isinstance(fill, SrgbColor) and fill.a == pytest.approx(fill_alpha)
        colors = [call.args[2] for call in renderer.line.call_args_list]
        assert all(isinstance(color, SrgbColor) for color in colors)
        if selection is None:
            assert any(color.a == pytest.approx(0.85) for color in colors)


def _local_ray(affine, ray):
    editor, entity = Mock(), Mock()
    editor.world_ray_from_viewport_point.return_value = ray
    entity.transform.global_affine.return_value = affine
    interaction = ProceduralMeshExtensionModel().viewport_interaction
    interaction.attach(editor, entity)
    return interaction._local_ray_from_viewport(0, 0)


def test_procedural_viewport_ray_roundtrips_oriented_nonuniform_entity_transform():
    affine = Affine3d(
        Basis3d(Vec3(0, 0, -2), Vec3(0, 3, 0), Vec3(0.5, 0, 0)),
        Vec3(1.0e12, -2.0e12, 3.0e12),
    )
    origin, direction = Vec3(0.25, -0.5, 2), Vec3(0, 0, -1)
    world = Ray3(affine.transform_point(origin), affine.transform_vector(direction).try_normalized())
    ray = _local_ray(affine, world)
    assert isinstance(ray, Ray3)
    assert tuple(ray.origin) == pytest.approx(tuple(origin))
    assert tuple(ray.direction) == pytest.approx(tuple(direction))


@pytest.mark.parametrize("affine", [
    Affine3d.scaling(1, 0, 1),
    Affine3d.from_translation(Vec3(float("nan"), 0, 0)),
])
def test_procedural_viewport_ray_rejects_invalid_entity_transform(affine):
    assert _local_ray(affine, Ray3(Vec3(0, 0, 1), Vec3(0, 0, -1))) is None


def test_native_procedural_wall_and_transform_params_use_shared_commands(model, panel, click_widget):
    document = model.component.document
    path = document.add_path_on_plane_from_points([(0, 0, 0), (1, 0, 0)], ProceduralPlane(), purpose="wall")
    sketch = document.find_sketch_id_for_path(path.id)
    wall = document.add_wall_operation_for_sketch(sketch, height=3.0, thickness=0.2)
    assert model.select_node(("operation", wall.id))
    _increment(panel, "height")
    assert wall.params["height"] == pytest.approx(3.1)
    panel.layout(panel.bounds)
    click_widget(_widget(panel, "param-alignment-left"))
    assert wall.params["alignment"] == "left"
    _increment(panel, "center-x")
    assert wall.params["center"] == pytest.approx([0.1, 0, 0])
    _increment(panel, f"wall-offset-{path.id}-1")
    assert wall.params["corner_height_offsets"][path.id] == pytest.approx([0, 0.1])

    assert model.select_node(("path", path.id))
    _increment(panel, "point-0-y")
    assert path.points[0] == pytest.approx((0, 0.1))
    output = model.component.entity.get_component(MeshComponent)
    assert output.mesh.vertices[:, 2].max() == pytest.approx(3.2)


def test_native_procedural_extrude_and_edit_source_sketch(model, panel, contour, click_widget):
    document = model.component.document
    sketch, _ = document.find_contour_ref(contour.id)
    assert model.select_node(("sketch", sketch.id))
    click_widget(_widget(panel, "extrude"))
    operation, = document.operations
    output = model.component.entity.get_component(MeshComponent)
    _increment(panel, "vector-z")
    assert operation.params["vector"] == pytest.approx([0, 0, 1.1])

    assert model.select_node(("plane", sketch.id))
    _increment(panel, "origin-x")
    assert sketch.plane.origin == pytest.approx((0.1, 0, 0))
    assert model.select_node(("contour", contour.id))
    _increment(panel, "point-1-x")
    assert contour.points[1] == pytest.approx((1.1, 0))
    assert output.mesh.vertices.max(axis=0) == pytest.approx((1.2, 1, 1.1))


@pytest.fixture
def viewport(scene, extension_context):
    # Orthographic view at an angle so sketch points and wall handles are distinct.
    eye = scene.create_entity("Eye")
    camera = CameraComponent()
    eye.add_component(camera)
    camera.projection_type = "orthographic"
    camera.ortho_size = 2
    eye.transform.set_global_position(Vec3(0, -3, 4))
    eye.transform.set_local_rotation(Quat.look_rotation(Vec3(0, 3, -4), Vec3.unit_z()))
    extension_context.viewport_geometry = ViewportGeometryController(
        get_camera=lambda: camera,
        get_viewport_widget=lambda: Rect(0, 0, 400, 400),
        get_interaction_system=lambda: None,
        get_editor_display=lambda: None,
        get_scene_tree_controller=lambda: None,
    )
    return extension_context


def _pointer(phase, x, y):
    event = ViewportPointerEvent()
    event.phase = phase
    event.button = 0
    event.action = int(phase == "down")
    event.screen = Vec2f(x, y)
    return event


def _drag(viewport, start, phase):
    states = []
    viewport.on_viewport_tool_state_changed = states.append
    assert viewport.dispatch_viewport_pointer(_pointer("down", *start))
    assert viewport.active_viewport_tools == 1
    assert viewport.dispatch_viewport_pointer(_pointer(phase, 350, 100))
    assert viewport.active_viewport_tools == 0
    assert states == [1, 0]
    assert not viewport.dispatch_viewport_pointer(_pointer("move", 300, 300))


def test_native_procedural_viewport_drag_uses_shared_interaction_and_updates_panel(model, panel, contour, viewport):
    document = model.component.document
    document.add_extrude_operation_for_sketch(document.find_sketch_id_for_contour(contour.id))
    assert model.select_node(("contour", contour.id))
    _drag(viewport, (300, 120), "up")
    assert contour.points[2] == pytest.approx((1.5, 1.25))
    assert _widget(panel, "status").name == "Status: Contour point P2 moved"
    output = model.component.entity.get_component(MeshComponent)
    assert output.mesh.vertices[:, 0].max() == pytest.approx(1.5)
    _increment(panel, "point-2-x")
    assert contour.points[2] == pytest.approx((1.6, 1.25))


@pytest.mark.parametrize("drag_kind", ["sketch", "wall_height"])
def test_native_procedural_viewport_cancel_ends_drag_without_final_update(model, contour, viewport, drag_kind):
    document = model.component.document
    if drag_kind == "sketch":
        assert model.select_node(("contour", contour.id))
        start = (300, 120)
    else:
        wall = document.add_wall_operation_for_sketch(document.find_sketch_id_for_contour(contour.id), height=1)
        assert model.select_node(("operation", wall.id))
        start = (200, 140)

    before = document.to_dict()
    _drag(viewport, start, "cancel")
    assert document.to_dict() == before
    assert model.snapshot.status == "Viewport drag cancelled"


def test_native_procedural_draw_click_uses_native_geometry_fallback(model, viewport):
    assert model.start_draw_sketch()
    click = EditorEntityClickEvent()
    click.screen = Vec2f(250, 140)
    assert viewport.dispatch_viewport_click(click)
    point, = model.controller.draft.points
    assert point == pytest.approx((0.5, 0.75, 0))
    assert model.snapshot.mode == "draw_sketch"

from __future__ import annotations
from termin.gui_native import tc_ui_document_create, tc_ui_document_destroy

from types import SimpleNamespace

import pytest

from termin.base._geom_native import Affine3d, Basis3d, Ray3, Vec3
from termin.csg.procedural_document import ProceduralMeshDocument, ProceduralPlane
from termin.editor_core.procedural_mesh_editor_extension import ProceduralMeshExtensionModel
from termin.editor_core.procedural_mesh_viewport_interaction import ProceduralMeshViewportInteraction
from termin.editor_native.component_extensions import NativeComponentExtensionContext
from termin.editor_native.metrics import EDITOR_UI_METRICS
from termin.editor_native.procedural_mesh_extension import (
    project_native_procedural_mesh_extension,
)
from termin.geombase import SrgbColor
from termin.gui_native import EventResult, PointerEvent, PointerEventType, Rect


class _Component:
    def __init__(self) -> None:
        self.document = ProceduralMeshDocument()
        self.auto_regenerate = True
        self.dirty_count = 0
        self.regenerate_count = 0

    def mark_dirty(self) -> None:
        self.dirty_count += 1

    def regenerate_if_needed(self) -> None:
        self.regenerate_count += 1


class _ComponentRef:
    def __init__(self, component: _Component) -> None:
        self._component = component

    def to_python(self) -> _Component:
        return self._component


def _find(root, debug_name: str):
    if root.debug_name == debug_name:
        return root
    for child in root.children:
        found = _find(child, debug_name)
        if found is not None:
            return found
    return None


def _click(widget) -> None:
    widget.bounds = Rect(0.0, 0.0, 80.0, 28.0)
    event = PointerEvent()
    event.x = 4.0
    event.y = 4.0
    event.type = PointerEventType.Down
    assert widget.dispatch_pointer_event(event) == EventResult.Handled
    event.type = PointerEventType.Up
    assert widget.dispatch_pointer_event(event) == EventResult.Handled


def _increment(widget) -> None:
    widget.bounds = Rect(0.0, 0.0, 80.0, 28.0)
    event = PointerEvent()
    event.type = PointerEventType.Down
    event.x = 75.0
    event.y = 4.0
    assert widget.dispatch_pointer_event(event) == EventResult.Handled


class _EntityTransform:
    def __init__(self, affine: Affine3d | None = None) -> None:
        self._affine = affine if affine is not None else Affine3d.identity()

    @property
    def global_position(self) -> Vec3:
        return self._affine.translation

    def global_affine(self) -> Affine3d:
        return self._affine

    def transform_point(self, point: Vec3) -> Vec3:
        return self._affine.transform_point(point)


class _Entity:
    name = "ProceduralMesh"

    def __init__(self, affine: Affine3d | None = None) -> None:
        self.transform = _EntityTransform(affine)

    def valid(self) -> bool:
        return True


class _Geometry:
    def __init__(self, world_ray: Ray3 | None = None) -> None:
        self._world_ray = world_ray

    def world_ray_from_viewport_point(self, x: float, y: float):
        if self._world_ray is not None:
            return self._world_ray
        return Ray3(
            Vec3((x - 100.0) / 100.0, (y - 100.0) / 100.0, 1.0),
            Vec3(0.0, 0.0, -1.0),
        )

    def project_world_point_to_viewport(self, point):
        return (100.0 + float(point.x) * 100.0, 100.0 + float(point.y) * 100.0)

    def world_point_on_entity_local_oxy_plane(self, x: float, y: float, _entity):
        return Vec3((x - 100.0) / 100.0, (y - 100.0) / 100.0, 0.0)


class _WallGeometry(_Geometry):
    def project_world_point_to_viewport(self, point):
        return (
            100.0 + float(point.x) * 100.0,
            100.0 + float(point.y) * 100.0 - float(point.z) * 100.0,
        )


def _viewport_pointer(phase: str, x: float, y: float, button: int = 0):
    return SimpleNamespace(
        phase=phase,
        screen=SimpleNamespace(x=x, y=y),
        delta=SimpleNamespace(x=0.0, y=0.0),
        button=button,
        action=1 if phase == "down" else 0,
        mods=0,
    )


def _viewport_click(x: float, y: float):
    return SimpleNamespace(
        entity=None,
        screen=SimpleNamespace(x=x, y=y),
        surface=SimpleNamespace(
            has_mesh_hit=False,
            has_world_point=False,
            mesh_triangle_index=0,
        ),
    )


def test_native_procedural_mesh_projector_mutates_shared_document_and_state():
    document = tc_ui_document_create()
    renders: list[bool] = []
    context = NativeComponentExtensionContext(
        engine=object(),
        document=document,
        request_render=lambda: renders.append(True),
        resource_manager=SimpleNamespace(),
    )
    component = _Component()
    extension = ProceduralMeshExtensionModel()
    extension.attach(context, object(), _ComponentRef(component))

    presentation = project_native_procedural_mesh_extension(extension, document)
    root = presentation.right_panel
    assert root is not None
    root.layout(Rect(0.0, 0.0, 340.0, 702.0))
    assert root.stable_id == "editor.inspector.extension.procedural-mesh"
    assert root.children[0].bounds.x == EDITOR_UI_METRICS.embedded_panel_padding
    title = _find(root, "native-procedural-title")
    assert title is not None
    assert title.bounds.height == EDITOR_UI_METRICS.section_row
    for debug_name in (
        "native-procedural-tool-row",
        "native-procedural-primitive-row",
        "native-procedural-operation-row",
        "native-procedural-action-row",
    ):
        row = _find(root, debug_name)
        assert row is not None
        assert row.bounds.height == EDITOR_UI_METRICS.compact_row
    summary = _find(root, "native-procedural-summary")
    selection = _find(root, "native-procedural-selection")
    status = _find(root, "native-procedural-status")
    assert summary is not None
    assert selection is not None
    assert status is not None

    box_button = _find(root, "native-procedural-primitive-box")
    assert box_button is not None
    _click(box_button)
    assert component.document is extension.controller.document
    assert len(component.document.operations) == 1
    operation = component.document.operations[0]
    assert extension.snapshot.selection == ("operation", operation.id)
    assert component.dirty_count == 1
    assert component.regenerate_count == 1
    assert "operations=1" in summary.name
    assert selection.name.startswith("Selection: operation ")
    assert status.name == "Status: Box added"
    assert renders

    size_x = _find(root, "native-procedural-param-size-x")
    assert size_x is not None
    _increment(size_x)
    assert component.document.operations[0].params["size"] == pytest.approx([1.1, 1.0, 1.0])
    assert component.dirty_count == 2
    assert component.regenerate_count == 2
    assert status.name == "Status: Parameters updated"

    sphere_button = _find(root, "native-procedural-primitive-sphere")
    subtract_button = _find(root, "native-procedural-boolean-subtract")
    tree_widget = _find(root, "native-procedural-document-tree")
    assert sphere_button is not None
    assert subtract_button is not None
    assert tree_widget is not None
    _click(sphere_button)
    _click(subtract_button)
    assert len(component.document.operations) == 3
    assert extension.snapshot.selection == (
        "operation",
        component.document.operations[-1].id,
    )

    tree_widget.bounds = Rect(0.0, 0.0, 330.0, 176.0)
    event = PointerEvent()
    event.type = PointerEventType.Down
    event.x = 60.0
    event.y = 34.0
    assert tree_widget.dispatch_pointer_event(event) == EventResult.Handled
    assert extension.snapshot.selection == ("operation", operation.id)

    assert extension.clear_document()
    assert component.document.operations == []
    assert component.dirty_count == 5
    assert "operations=0" in summary.name
    extension.detach()
    tc_ui_document_destroy(document)


def test_procedural_mesh_model_rejects_commands_without_component_cleanly():
    extension = ProceduralMeshExtensionModel()
    assert not extension.ensure_component_document()


def test_procedural_viewport_overlay_styles_are_authored_srgb_colors():
    selected = ProceduralMeshViewportInteraction._solid_style(True)
    unselected = ProceduralMeshViewportInteraction._solid_style(False)

    assert isinstance(selected.fill_color, SrgbColor)
    assert isinstance(selected.edge_color, SrgbColor)
    assert isinstance(unselected.fill_color, SrgbColor)
    assert isinstance(unselected.edge_color, SrgbColor)
    assert selected.fill_color.a == pytest.approx(0.32)
    assert unselected.edge_color.a == pytest.approx(0.85)


def test_procedural_viewport_overlay_preserves_downward_extrusion_winding():
    component = _Component()
    document = component.document
    contour = document.add_contour_from_points([(0, 0, 1), (2, 0, 1), (2, 1, 1), (0, 1, 1)])
    sketch = document.find_sketch_id_for_contour(contour.id)
    assert document.add_extrude_operation_for_sketch(sketch, vector=(0, 0, -0.5)) is not None
    controller = SimpleNamespace(document=document, selection=None, draft=SimpleNamespace(points=[]))
    interaction = ProceduralMeshViewportInteraction(SimpleNamespace(component=component, controller=controller))
    triangles = []
    renderer = SimpleNamespace(
        triangle=lambda a, b, c, *_: triangles.append((a, b, c)),
        line=lambda *_: None,
        sphere_wireframe=lambda *_: None,
    )
    interaction._draw_document_debug(renderer, _EntityTransform())
    assert sum(a.dot(b.cross(c)) for a, b, c in triangles) / 6 == pytest.approx(1.0)


def test_procedural_viewport_ray_roundtrips_oriented_nonuniform_entity_transform():
    affine = Affine3d(
        Basis3d(
            Vec3(0.0, 0.0, -2.0),
            Vec3(0.0, 3.0, 0.0),
            Vec3(0.5, 0.0, 0.0),
        ),
        Vec3(1.0e12, -2.0e12, 3.0e12),
    )
    local_origin = Vec3(0.25, -0.5, 2.0)
    local_direction = Vec3(0.0, 0.0, -1.0)
    world_direction = affine.transform_vector(local_direction).try_normalized()
    assert world_direction is not None

    interaction = ProceduralMeshViewportInteraction(SimpleNamespace())
    interaction._editor = _Geometry(Ray3(affine.transform_point(local_origin), world_direction))
    interaction._entity = _Entity(affine)

    ray = interaction._local_ray_from_viewport(0.0, 0.0)

    assert isinstance(ray, Ray3)
    assert tuple(ray.origin) == pytest.approx(tuple(local_origin))
    assert tuple(ray.direction) == pytest.approx(tuple(local_direction))


@pytest.mark.parametrize(
    "affine",
    [
        Affine3d.scaling(1.0, 0.0, 1.0),
        Affine3d.from_translation(Vec3(float("nan"), 0.0, 0.0)),
    ],
)
def test_procedural_viewport_ray_rejects_invalid_entity_transform(affine):
    interaction = ProceduralMeshViewportInteraction(SimpleNamespace())
    interaction._editor = _Geometry(Ray3(Vec3(0.0, 0.0, 1.0), Vec3(0.0, 0.0, -1.0)))
    interaction._entity = _Entity(affine)

    assert interaction._local_ray_from_viewport(0.0, 0.0) is None


def test_native_procedural_wall_and_transform_params_use_shared_commands():
    component = _Component()
    path = component.document.add_path_on_plane_from_points(
        [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0)],
        ProceduralPlane(),
        purpose="wall",
    )
    assert path is not None
    sketch_id = component.document.find_sketch_id_for_path(path.id)
    operation = component.document.add_wall_operation_for_sketch(
        sketch_id,
        height=3.0,
        thickness=0.2,
    )
    assert operation is not None

    document = tc_ui_document_create()
    context = NativeComponentExtensionContext(
        engine=object(),
        document=document,
        request_render=lambda: None,
        resource_manager=SimpleNamespace(),
    )
    extension = ProceduralMeshExtensionModel()
    extension.attach(context, object(), _ComponentRef(component))
    presentation = project_native_procedural_mesh_extension(extension, document)
    root = presentation.right_panel
    assert root is not None
    assert extension.select_node(("operation", operation.id))

    height = _find(root, "native-procedural-param-height")
    assert height is not None
    _increment(height)
    assert operation.params["height"] == pytest.approx(3.1)

    align_left = _find(root, "native-procedural-param-alignment-left")
    assert align_left is not None
    _click(align_left)
    assert operation.params["alignment"] == "left"

    center_x = _find(root, "native-procedural-param-center-x")
    assert center_x is not None
    _increment(center_x)
    assert operation.params["center"] == pytest.approx([0.1, 0.0, 0.0])

    corner = _find(root, f"native-procedural-param-wall-offset-{path.id}-1")
    assert corner is not None
    _increment(corner)
    assert operation.params["corner_height_offsets"][path.id] == pytest.approx([0.0, 0.1])
    assert component.dirty_count == 4
    assert component.regenerate_count == 4
    extension.detach()
    tc_ui_document_destroy(document)


def test_native_procedural_extrude_vector_uses_shared_command():
    component = _Component()
    contour = component.document.add_contour_on_plane_from_points(
        [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (1.0, 1.0, 0.0)],
        ProceduralPlane(),
    )
    assert contour is not None
    document = tc_ui_document_create()
    context = NativeComponentExtensionContext(
        engine=object(),
        document=document,
        request_render=lambda: None,
        resource_manager=SimpleNamespace(),
    )
    extension = ProceduralMeshExtensionModel()
    extension.attach(context, object(), _ComponentRef(component))
    presentation = project_native_procedural_mesh_extension(extension, document)
    root = presentation.right_panel
    assert root is not None
    sketch_id = component.document.find_sketch_id_for_contour(contour.id)
    assert extension.select_node(("sketch", sketch_id))
    assert extension.extrude_selected()
    operation = component.document.operations[-1]
    vector_z = _find(root, "native-procedural-param-vector-z")
    assert vector_z is not None
    _increment(vector_z)
    assert operation.params["vector"] == pytest.approx([0.0, 0.0, 1.1])
    assert component.dirty_count == 2
    assert component.regenerate_count == 2
    extension.detach()
    tc_ui_document_destroy(document)


def test_native_procedural_plane_contour_and_path_point_params():
    component = _Component()
    contour = component.document.add_contour_on_plane_from_points(
        [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (1.0, 1.0, 0.0)],
        ProceduralPlane(),
    )
    path = component.document.add_path_on_plane_from_points(
        [(0.0, 0.0, 0.0), (0.0, 1.0, 0.0)],
        ProceduralPlane(),
        purpose="wall",
    )
    assert contour is not None
    assert path is not None
    document = tc_ui_document_create()
    context = NativeComponentExtensionContext(
        engine=object(),
        document=document,
        request_render=lambda: None,
        resource_manager=SimpleNamespace(),
    )
    extension = ProceduralMeshExtensionModel()
    extension.attach(context, object(), _ComponentRef(component))
    presentation = project_native_procedural_mesh_extension(extension, document)
    root = presentation.right_panel
    assert root is not None

    sketch_id = component.document.find_sketch_id_for_contour(contour.id)
    assert extension.select_node(("plane", sketch_id))
    origin_x = _find(root, "native-procedural-param-origin-x")
    assert origin_x is not None
    _increment(origin_x)
    sketch = component.document.find_sketch(sketch_id)
    assert sketch is not None
    assert sketch.plane.origin == pytest.approx((0.1, 0.0, 0.0))

    assert extension.select_node(("contour", contour.id))
    contour_x = _find(root, "native-procedural-param-point-1-x")
    assert contour_x is not None
    _increment(contour_x)
    assert contour.points[1] == pytest.approx((1.1, 0.0))

    assert extension.select_node(("path", path.id))
    path_y = _find(root, "native-procedural-param-point-0-y")
    assert path_y is not None
    _increment(path_y)
    assert path.points[0] == pytest.approx((0.0, 0.1))
    assert component.dirty_count == 3
    assert component.regenerate_count == 3
    extension.detach()
    tc_ui_document_destroy(document)


def test_native_procedural_viewport_drag_uses_shared_interaction_and_updates_panel():
    component = _Component()
    contour = component.document.add_contour_on_plane_from_points(
        [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (1.0, 1.0, 0.0)],
        ProceduralPlane(),
    )
    assert contour is not None
    document = tc_ui_document_create()
    tool_states: list[int] = []
    context = NativeComponentExtensionContext(
        engine=object(),
        document=document,
        request_render=lambda: None,
        resource_manager=SimpleNamespace(),
        viewport_geometry=_Geometry(),
        on_viewport_tool_state_changed=tool_states.append,
    )
    extension = ProceduralMeshExtensionModel()
    extension.attach(context, _Entity(), _ComponentRef(component))
    presentation = project_native_procedural_mesh_extension(extension, document)
    root = presentation.right_panel
    assert root is not None
    assert extension.select_node(("contour", contour.id))

    assert context.dispatch_viewport_pointer(_viewport_pointer("down", 200.0, 200.0))
    assert context.active_viewport_tools == 1
    assert context.dispatch_viewport_pointer(_viewport_pointer("up", 250.0, 225.0))

    assert context.active_viewport_tools == 0
    assert tool_states == [1, 0]
    assert contour.points[2] == pytest.approx((1.5, 1.25))
    point_x = _find(root, "native-procedural-param-point-2-x")
    point_y = _find(root, "native-procedural-param-point-2-y")
    status = _find(root, "native-procedural-status")
    assert point_x is not None
    assert point_y is not None
    assert status is not None
    assert status.name == "Status: Contour point P2 moved"
    assert component.dirty_count == 1
    assert component.regenerate_count == 1
    extension.detach()
    tc_ui_document_destroy(document)


@pytest.mark.parametrize("drag_kind", ["sketch", "wall_height"])
def test_native_procedural_viewport_cancel_ends_drag_without_final_update(drag_kind: str):
    component = _Component()
    contour = component.document.add_contour_on_plane_from_points(
        [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (1.0, 1.0, 0.0)],
        ProceduralPlane(),
    )
    assert contour is not None
    document = tc_ui_document_create()
    tool_states: list[int] = []
    context = NativeComponentExtensionContext(
        engine=object(),
        document=document,
        request_render=lambda: None,
        resource_manager=SimpleNamespace(),
        viewport_geometry=_Geometry(),
        on_viewport_tool_state_changed=tool_states.append,
    )
    extension = ProceduralMeshExtensionModel()
    extension.attach(context, _Entity(), _ComponentRef(component))
    if drag_kind == "sketch":
        assert extension.select_node(("contour", contour.id))
        down = _viewport_pointer("down", 200.0, 200.0)
    else:
        sketch = component.document.items[0]
        wall = component.document.add_wall_operation_for_sketch(sketch.id, height=1.0)
        assert wall is not None
        assert extension.select_node(("operation", wall.id))
        context.viewport_geometry = _WallGeometry()
        down = _viewport_pointer("down", 100.0, 0.0)

    before = component.document.to_dict()
    assert context.dispatch_viewport_pointer(down)
    assert context.active_viewport_tools == 1
    assert context.dispatch_viewport_pointer(_viewport_pointer("cancel", 250.0, 225.0))

    assert context.active_viewport_tools == 0
    assert tool_states == [1, 0]
    assert component.document.to_dict() == before
    assert extension.snapshot.status == "Viewport drag cancelled"
    assert not context.dispatch_viewport_pointer(_viewport_pointer("move", 300.0, 300.0))
    extension.detach()
    tc_ui_document_destroy(document)


def test_native_procedural_draw_click_uses_native_geometry_fallback():
    component = _Component()
    document = tc_ui_document_create()
    context = NativeComponentExtensionContext(
        engine=object(),
        document=document,
        request_render=lambda: None,
        resource_manager=SimpleNamespace(),
        viewport_geometry=_Geometry(),
    )
    extension = ProceduralMeshExtensionModel()
    extension.attach(context, _Entity(), _ComponentRef(component))

    assert extension.start_draw_sketch()
    assert context.dispatch_viewport_click(_viewport_click(150.0, 175.0))
    assert extension.controller.draft.points == pytest.approx([(0.5, 0.75, 0.0)])
    assert extension.snapshot.mode == "draw_sketch"
    extension.detach()
    tc_ui_document_destroy(document)

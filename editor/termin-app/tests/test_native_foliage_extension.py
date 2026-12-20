from __future__ import annotations
from termin.gui_native import tc_ui_document_create, tc_ui_document_destroy

import math
from itertools import combinations
from types import SimpleNamespace
from uuid import uuid4

import numpy as np
import pytest

from termin.editor_core.foliage_layer_editor_extension import FoliageLayerEditorExtension, _StampSurface, _color
from termin.editor_native.component_extensions import NativeComponentExtensionContext
from termin.editor_native.foliage_extension import project_native_foliage_extension
from termin.editor_native.metrics import EDITOR_UI_METRICS
from termin.foliage import FoliageInstance, TcFoliageData
from termin.geombase import Quat, SrgbColor, Vec3
from termin.gui_native import Rect
from termin.mesh import Mesh3, TcMesh
from termin.mesh.components import MeshComponent
from termin.scene import TcScene


class _ComponentRef:
    def __init__(self, component: object) -> None:
        self._component = component

    def to_python(self) -> object:
        return self._component


@pytest.fixture
def brush(tmp_path):
    scene = TcScene.create("brush")
    layer = scene.create_entity("layer")
    parent = scene.create_entity("parent")
    layer.set_parent(parent)
    handle = TcFoliageData.declare(str(uuid4()), "brush", str(tmp_path / "brush.tfoliage"))
    assert handle.set_instances([])
    component = SimpleNamespace(foliage_uuid=handle.uuid, scale_min=1.0, scale_max=1.0)
    document = tc_ui_document_create()
    context = NativeComponentExtensionContext(
        engine=object(), document=document, request_render=lambda: None, resource_manager=object()
    )
    extension = FoliageLayerEditorExtension()
    extension.attach(context, layer, _ComponentRef(component))

    def click(mode, point, normal, *, mesh=None, count=1, density=1.0, spacing=0.25, slope=50.0):
        component.density = density
        component.min_spacing = spacing
        component.slope_limit_degrees = slope
        extension.set_mode(mode)
        extension.change_count(count - extension.snapshot.stamp_count)
        surface = SimpleNamespace(has_mesh_hit=True, mesh_point=point, mesh_normal=normal, entity=mesh)
        assert context.dispatch_viewport_click(SimpleNamespace(surface=surface))

    try:
        yield handle, parent.transform, layer.transform, click
    finally:
        extension.detach()
        tc_ui_document_destroy(document)
        scene.destroy()


@pytest.fixture
def ledge():
    """Two quads meet at world x=2. The right quad rises 0.5 m per metre."""
    data = Mesh3(
        vertices=np.array([
            [-2, 0, 0], [0, 0, 0], [2, 0, 2],
            [-2, 4, 0], [0, 4, 0], [2, 4, 2],
        ], dtype=np.float32),
        triangles=np.array([[0, 1, 4], [0, 4, 3], [1, 2, 5], [1, 5, 4]], dtype=np.uint32),
        name="brush-ledge",
    )
    scene = TcScene.create("support")
    try:
        entity = scene.create_entity("ledge")
        entity.transform.set_local_position(Vec3(2, 1, -1))
        entity.transform.set_local_scale(Vec3(2, 1, 1))
        component = MeshComponent()
        component.mesh = TcMesh.from_mesh3(data, f"brush-ledge-{uuid4()}")
        entity.add_component(component)
        yield entity
    finally:
        scene.destroy()


def test_dense_stamp_matches_simple_surface_on_transformed_ledge(ledge):
    ledge.transform.set_local_rotation(Quat.from_axis_angle(Vec3.unit_y(), 0.3))
    normal = ledge.transform.global_rotation.rotate(Vec3.up())
    simple = _StampSurface.from_entity(ledge, normal)
    # Subdivide the same piecewise planar ledge into many index blocks.
    x, y = np.meshgrid(np.linspace(-2, 2, 33), np.linspace(0, 4, 33))
    positions = np.stack((x, y, np.maximum(x, 0)), axis=-1).astype(np.float32)
    starts = np.arange(x.size, dtype=np.uint32).reshape(x.shape)[:-1, :-1]
    triangles = starts.ravel()[:, None] + np.array([0, 1, 34, 0, 34, 33], dtype=np.uint32)
    data = Mesh3(vertices=positions.reshape(-1, 3), triangles=triangles.reshape(-1, 3), name="dense-ledge")
    ledge.get_component(MeshComponent).mesh = TcMesh.from_mesh3(data, f"dense-ledge-{uuid4()}")
    dense = _StampSurface.from_entity(ledge, normal)
    for x in (-1.75, -0.75, 0.125, 0.23):
        for y in (-0.001, 0, 0.001, 1.42, 4, 4.001):
            point = simple.to_world.transform_point(Vec3(x, y, 0))
            expected = simple.project(point, 0.5)
            actual = dense.project(point, 0.5)
            assert (actual is None) == (expected is None)
            if expected is not None:
                assert tuple(actual.world_point) == pytest.approx(tuple(expected.world_point), abs=1e-6)
                assert tuple(actual.world_normal) == pytest.approx(tuple(expected.world_normal), abs=1e-6)


def test_paint_density_caps_repeated_stamps_and_count_bounds_attempts(brush, ledge):
    handle, _, _, click = brush
    for expected in [2, 3, 3]:
        click("paint", Vec3(1, 2, -1), Vec3.up(), mesh=ledge, count=2, density=3, spacing=0)
        assert handle.instance_count == expected
    assert handle.reload()
    assert handle.instance_count == 3  # ceil(3 * pi * 0.5**2)
    version = handle.version
    click("paint", Vec3(1, 2, -1), Vec3.up(), mesh=ledge, count=32, density=3, spacing=0)
    assert handle.version == version


@pytest.mark.parametrize("slope", [25.0, 30.0])
def test_paint_reprojects_each_root_and_checks_individual_world_slopes(brush, ledge, slope):
    handle, _, _, click = brush
    center = Vec3(2, 1, -1)
    click("paint", center, Vec3.up(), mesh=ledge, count=64, density=100, spacing=0, slope=slope)
    assert handle.reload()
    roots = handle.instances
    assert 0 < len(roots) < 64
    assert any(root.px < 2.0 for root in roots)
    assert any(root.px > 2.0 for root in roots) == (slope == 30.0)
    for root in roots:
        assert root.py >= 1.0  # No supporting mesh below the ledge.
        assert (Vec3(root.px, root.py, root.pz) - center).norm() <= 0.5
        assert root.pz == pytest.approx(-1.0 + max(0.0, root.px - 2.0) * 0.5, abs=1.0e-6)
        expected = Vec3(-0.5, 0, 1).normalized() if root.px > 2.0 else Vec3.up()
        assert (root.nx, root.ny, root.nz) == pytest.approx(tuple(expected), abs=1.0e-6)


def test_paint_spacing_checks_neighbours_outside_radius_and_within_stamp_in_world_units(brush, ledge):
    handle, parent, layer, click = brush
    parent.set_local_scale(Vec3(2.0, 0.5, 1.0))
    first = FoliageInstance()
    first.px, first.py, first.pz = 1.55 / 2.0, 4, -1
    assert handle.set_instances([first])
    for _ in range(2):
        click("paint", Vec3(1, 2, -1), Vec3.up(), mesh=ledge, count=128, density=500, spacing=0.22)
    assert handle.reload()
    points = [layer.transform_point(Vec3(i.px, i.py, i.pz)) for i in handle.instances]
    assert 3 < len(points) < 128
    assert all((a - b).norm() >= 0.22 for a, b in combinations(points, 2))


def test_paint_rejects_steep_center_and_invalid_settings_without_saving(brush, ledge):
    handle, _, _, click = brush
    version = handle.version
    center = Vec3(1, 2, -1)
    click("paint", center, Vec3(1, 0, 1), mesh=ledge, count=32, density=0.01, spacing=4, slope=5)
    click("paint", center, Vec3.zero())
    for settings in (dict(density=0), dict(density=math.inf), dict(spacing=-1), dict(slope=math.nan)):
        click("paint", center, Vec3.up(), **settings)
    assert handle.version == version
    assert handle.instance_count == 0


def test_paint_includes_exact_spacing_and_slope_thresholds(brush):
    handle, _, _, click = brush
    for x in (0.0, 0.125, 0.25):
        click("paint", Vec3(x, 0, 0), Vec3(1, 0, 1), slope=45, density=100, spacing=0.25)
    assert handle.reload()
    assert [root.px for root in handle.instances] == [0.0, 0.25]


@pytest.mark.parametrize("scale", [1.0, 2.0])
def test_erase_includes_world_boundary_and_preserves_outside_roots(brush, scale):
    handle, _, layer, click = brush
    layer.set_local_scale(Vec3(scale, 1, 1))
    roots = []
    for distance in (0.25, 0.5, 0.8):
        root = FoliageInstance()
        root.px = distance / scale
        roots.append(root)
    assert handle.set_instances(roots)
    assert handle.save()
    click("erase", Vec3(0, 0, 0), Vec3(0, 0, 1))
    assert handle.reload()
    assert [root.px for root in handle.instances] == pytest.approx([0.8 / scale])
    version = handle.version
    click("erase", Vec3(0, 0, 0), Vec3(0, 0, 1))
    assert handle.version == version


def test_brush_uses_full_parent_basis_for_roots_and_rotation_for_growth(brush):
    handle, parent, layer, click = brush
    parent.set_local_position(Vec3(4, -2, 1))
    parent.set_local_scale(Vec3(2, 0.5, 1))
    parent.set_local_rotation(Quat.from_axis_angle(Vec3(0, 1, 0), 0.3))
    layer.set_local_rotation(Quat.from_axis_angle(Vec3(0, 0, 1), math.pi / 4))
    center = Vec3(4, -2, 1)
    normal = Vec3(1, 0, 1)
    for offset in (Vec3(0, 0.4, 0), Vec3(0.8, 0, 0)):
        click("paint", center + offset, normal)
    assert handle.reload()
    inside, outside = handle.instances
    for root, point in ((inside, (4, -1.6, 1)), (outside, (4.8, -2, 1))):
        world = layer.transform_point(Vec3(root.px, root.py, root.pz))
        growth = layer.global_rotation.rotate(Vec3(root.nx, root.ny, root.nz))
        assert tuple(world) == pytest.approx(point, abs=1e-6)
        assert tuple(growth) == pytest.approx(tuple(normal / normal.norm()), abs=1e-6)
    click("erase", center, normal)
    assert handle.reload()
    assert [root.px for root in handle.instances] == [outside.px]


def _find(root, debug_name: str):
    if root.debug_name == debug_name:
        return root
    for child in root.children:
        found = _find(child, debug_name)
        if found is not None:
            return found
    return None


def test_native_foliage_projector_tracks_shared_extension_state_and_lifetime():
    document = tc_ui_document_create()
    renders: list[bool] = []
    context = NativeComponentExtensionContext(
        engine=object(),
        document=document,
        request_render=lambda: renders.append(True),
        resource_manager=SimpleNamespace(external_assets=object()),
    )
    component = SimpleNamespace(foliage_uuid="", scale_min=0.8, scale_max=1.2)
    extension = FoliageLayerEditorExtension()
    extension.attach(context, object(), _ComponentRef(component))

    presentation = project_native_foliage_extension(extension, document)
    root = presentation.right_panel
    assert root is not None
    root.layout(Rect(0.0, 0.0, 340.0, 178.0))
    assert root.stable_id == "editor.inspector.extension.foliage"
    assert root.children[0].bounds.x == EDITOR_UI_METRICS.embedded_panel_padding
    assert root.children[0].bounds.height == EDITOR_UI_METRICS.section_row
    assert root.children[3].bounds.height == EDITOR_UI_METRICS.compact_row
    mode_label = _find(root, "native-foliage-mode")
    radius_label = _find(root, "native-foliage-radius")
    count_label = _find(root, "native-foliage-count")
    assert mode_label is not None
    assert radius_label is not None
    assert count_label is not None
    assert mode_label.name == "Mode: Off"

    extension.set_mode("paint")
    extension.change_radius(0.1)
    extension.change_count(2)
    assert context.active_viewport_tools == 1
    assert mode_label.name == "Mode: Paint"
    assert radius_label.name == "Radius: 0.60 m"
    assert count_label.name == "Count (max): 3"
    assert renders

    extension.detach()
    assert context.active_viewport_tools == 0
    assert not context.dispatch_viewport_click(object())
    assert not context.dispatch_viewport_key(object())
    tc_ui_document_destroy(document)


def test_foliage_overlay_colors_are_authored_srgb_colors():
    color = _color((0.35, 1.0, 0.25, 0.5))
    assert isinstance(color, SrgbColor)
    assert tuple(color) == pytest.approx((0.35, 1.0, 0.25, 0.5))


def test_native_component_extension_context_dispatches_latest_handler_first():
    document = tc_ui_document_create()
    context = NativeComponentExtensionContext(
        engine=object(),
        document=document,
        request_render=lambda: None,
        resource_manager=object(),
    )
    calls: list[str] = []

    def first(_event: object) -> bool:
        calls.append("first")
        return True

    def second(_event: object) -> bool:
        calls.append("second")
        return False

    context.add_viewport_click_interceptor(first)
    context.add_viewport_click_interceptor(second)
    context.add_viewport_pointer_handler(first)
    context.add_viewport_pointer_handler(second)
    assert context.dispatch_viewport_click(object())
    assert calls == ["second", "first"]
    calls.clear()
    assert context.dispatch_viewport_pointer(SimpleNamespace(phase="down", button=0))
    assert calls == ["second", "first"]
    context.remove_viewport_pointer_handler(second)
    context.remove_viewport_pointer_handler(first)
    context.remove_viewport_click_interceptor(second)
    context.remove_viewport_click_interceptor(first)
    tc_ui_document_destroy(document)


def test_native_component_extension_context_retains_pointer_owner_until_terminal_event():
    document = tc_ui_document_create()
    context = NativeComponentExtensionContext(
        engine=object(),
        document=document,
        request_render=lambda: None,
        resource_manager=object(),
    )
    calls: list[tuple[str, str, int]] = []
    late_enabled = False

    def owner(event: object) -> bool:
        calls.append(("owner", event.phase, event.button))
        return event.phase == "down"

    def late(event: object) -> bool:
        calls.append(("late", event.phase, event.button))
        return late_enabled

    context.add_viewport_pointer_handler(owner)
    context.add_viewport_pointer_handler(late)
    down = SimpleNamespace(phase="down", button=0)
    move = SimpleNamespace(phase="move", button=-1)
    wrong_up = SimpleNamespace(phase="up", button=1)
    up = SimpleNamespace(phase="up", button=0)

    assert context.dispatch_viewport_pointer(down)
    late_enabled = True
    assert context.dispatch_viewport_pointer(move)
    assert context.dispatch_viewport_pointer(wrong_up)
    assert context.dispatch_viewport_pointer(up)
    assert calls == [
        ("late", "down", 0),
        ("owner", "down", 0),
        ("owner", "move", -1),
        ("owner", "up", 1),
        ("owner", "up", 0),
    ]

    assert context.dispatch_viewport_pointer(down)
    assert context.dispatch_viewport_pointer(SimpleNamespace(phase="cancel", button=0))
    assert calls[-2:] == [("late", "down", 0), ("late", "cancel", 0)]
    tc_ui_document_destroy(document)


def test_native_component_extension_context_retains_provisional_owner_after_down_failure():
    document = tc_ui_document_create()
    context = NativeComponentExtensionContext(
        engine=object(),
        document=document,
        request_render=lambda: None,
        resource_manager=object(),
    )
    phases: list[str] = []

    def failing_owner(event: object) -> bool:
        phases.append(event.phase)
        if event.phase == "down":
            raise RuntimeError("expected down failure")
        return True

    context.add_viewport_pointer_handler(failing_owner)
    with pytest.raises(RuntimeError, match="expected down failure"):
        context.dispatch_viewport_pointer(SimpleNamespace(phase="down", button=0))
    assert context.dispatch_viewport_pointer(SimpleNamespace(phase="cancel", button=0))
    assert phases == ["down", "cancel"]
    assert context._pointer_owner is None
    tc_ui_document_destroy(document)

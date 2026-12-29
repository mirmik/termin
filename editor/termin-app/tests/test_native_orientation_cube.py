from math import atan2, hypot

import pytest

from termin.editor_core.orientation_cube_geometry import build_orientation_cube
from termin.geombase import Quat, Ray3, Vec3
from termin.gui_native import EventResult, PointerEvent, PointerEventType, Rect, Size


@pytest.fixture
def cube(editor_viewport):
    document = editor_viewport.document
    assert document.add_root(editor_viewport.root.parent.handle)
    document.layout_roots(Rect(0, 0, 800, 600))
    return editor_viewport._orientation_cube


@pytest.fixture
def scene_events(editor_viewport):
    events = []
    editor_viewport.interaction.on_viewport_pointer_event = lambda event: events.append(event.phase) or True
    return events


def _aim(cube, camera, direction):
    x, y, z = direction
    azimuth = atan2(x, -y) if x or y else 0.0
    # Aim slightly off the normal so a missing snap cannot pass the rotation check.
    elevation = atan2(z, hypot(x, y)) - 0.02
    camera.entity.transform.set_local_rotation(
        Quat.from_axis_angle(Vec3.unit_z(), azimuth) * Quat.from_axis_angle(Vec3.unit_x(), -elevation)
    )
    bounds = cube.view.widget.bounds_in_document
    # Evaluate the camera provider without rendering a GPU frame.
    cube.view.set_camera_provider(None)
    cube.view.camera = cube._provide_camera(Size(bounds.width, bounds.height))
    return bounds.x + bounds.width / 2, bounds.y + bounds.height / 2


def _pointer(document, kind, position, button=0):
    event = PointerEvent()
    event.type = kind
    event.x, event.y = position
    event.button = button
    return document.dispatch_pointer_event(event)


def _click(document, position, button=0):
    for kind in (PointerEventType.Down, PointerEventType.Up):
        assert _pointer(document, kind, position, button) == EventResult.Handled


def _direction(camera):
    return camera.entity.transform.global_rotation.rotate(-Vec3.unit_y())


def test_each_cube_patch_snaps_the_camera_to_its_normal(editor_viewport, cube, scene_events, request_ui_render):
    camera = editor_viewport.camera
    for patch in build_orientation_cube():
        normal = Vec3(*patch.direction)
        hit = cube.scene.hit_test(Ray3(normal * 4, -normal))
        assert hit is not None and hit.item.handle == cube._items[patch.key].handle, patch.key
        center = _aim(cube, camera, patch.direction)
        request_ui_render.reset_mock()
        _click(editor_viewport.document, center)
        assert (_direction(camera) - normal).norm() < 1e-8, patch.key
        axis = sum(value != 0 for value in patch.direction) == 1
        assert camera.axis_view == axis, patch.key
        assert request_ui_render.called, patch.key
    assert "down" not in scene_events


def test_cube_remains_anchored_and_clickable_after_resize_and_rebind(editor_viewport, cube):
    viewport = editor_viewport
    before = cube.view.widget.bounds_in_document
    viewport.document.layout_roots(Rect(0, 0, 1100, 750))
    after = cube.view.widget.bounds_in_document
    assert (after.x - before.x, after.y - before.y) == pytest.approx((300, 0))
    assert (before.width, before.height) == (after.width, after.height) == (160, 160)

    widget_count = viewport.document.live_widget_count
    viewport.unbind_camera_overlay()
    assert not cube.view.widget.enabled
    viewport.attachment.attach(viewport.attachment.scene)
    viewport.rebind_input_manager()
    assert cube.view.widget.enabled
    assert viewport.document.live_widget_count == widget_count
    center = _aim(cube, viewport.camera, Vec3.unit_z())
    _click(viewport.document, center)
    assert viewport.camera.axis_view
    assert (_direction(viewport.camera) - Vec3.unit_z()).norm() < 1e-8

    scene, root = cube.scene, cube.root
    cube.view.set_camera_provider(cube._provide_camera)
    cube.close()
    cube.close()
    assert not scene.valid and not root.alive


def test_cube_keeps_capture_but_ignores_outside_release_and_right_click(editor_viewport, cube, scene_events):
    document = editor_viewport.document
    camera = editor_viewport.camera
    center = _aim(cube, camera, -Vec3.unit_y())
    initial = _direction(camera)
    outside = (20, 350)
    assert _pointer(document, PointerEventType.Down, center) == EventResult.Handled
    assert _pointer(document, PointerEventType.Move, outside) == EventResult.Handled
    assert _pointer(document, PointerEventType.Up, outside) == EventResult.Handled
    assert not camera.axis_view and (_direction(camera) - initial).norm() < 1e-8
    _click(document, center, button=1)
    assert not camera.axis_view and (_direction(camera) - initial).norm() < 1e-8
    assert "down" not in scene_events and "up" not in scene_events

    _click(document, outside)
    assert [phase for phase in scene_events if phase != "move"] == ["down", "up"]
    assert not camera.axis_view

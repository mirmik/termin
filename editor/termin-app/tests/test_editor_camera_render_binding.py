"""Exercise the editor camera through the actual target and viewport adapters."""

import json
import subprocess
import sys
import textwrap
from unittest.mock import Mock

import pytest

from termin.editor._editor_native import EditorCameraComponent
from termin.geombase import Rect2, Vec3
from termin.scene import Entity


def test_editor_camera_target_and_picking_use_interpolated_projection(editor_scene, viewport_display):
    entity = Entity(name="editor-camera")
    entity.add_component_by_name("EditorCameraComponent")
    camera = entity.get_component_by_type("EditorCameraComponent")
    assert entity.scene is None
    camera.aspect = 4.0 / 3.0
    camera.near_clip = 0.1
    camera.far_clip = 100.0
    render = Mock()
    camera.request_render_callback = render
    viewport, = viewport_display.viewports
    viewport.pixel_rect = (0, 0, 800, 600)
    target = viewport.render_target
    target.scene = editor_scene
    target.camera = camera
    try:
        assert isinstance(target.camera, EditorCameraComponent)
        assert target.camera.c_component_ptr() == camera.c_component_ptr()
        plane_point = Vec3(1.0, 5.0, 0.5)
        rect = Rect2(0.0, 0.0, 800.0, 600.0)
        baseline = camera.try_project_world_point(plane_point, rect)
        assert baseline is not None
        camera.enter_axis_view(5.0)
        for dt in (0.0, 0.05, 0.05, 0.2):
            camera.update(dt)
            projected = camera.try_project_world_point(plane_point, rect)
            assert projected is not None
            ray = viewport.screen_point_to_ray(projected.screen.x, projected.screen.y)
            assert ray is not None
            hit = ray.try_intersect_plane(Vec3(0.0, 5.0, 0.0), Vec3(0.0, 1.0, 0.0))
            assert hit is not None and (hit - plane_point).norm() < 1e-5
            assert abs(projected.screen.x - baseline.screen.x) < 1e-8
            assert abs(projected.screen.y - baseline.screen.y) < 1e-8
        render.assert_called()
        assert not camera.transitioning
        render.reset_mock()
        camera.update(0.1)
        render.assert_not_called()
    finally:
        camera.request_render_callback = None
        target.camera = None
        target.scene = None


def test_pixel_perfect_camera_survives_serialization(scene):
    source = scene.create_entity("game-camera")
    source.add_component_by_name("CameraComponent")
    camera = source.get_component_by_type("CameraComponent")
    camera.projection_type = "orthographic"
    camera.pixel_perfect = True
    camera.logical_width = 319
    camera.logical_height = 181
    camera.pixels_per_unit = 24.0
    envelope = source.get_tc_component("CameraComponent").serialize()
    data = json.loads(json.dumps(envelope["data"]))

    target = scene.create_entity("restored-camera")
    target.add_component_by_name("CameraComponent")
    target.get_tc_component("CameraComponent").deserialize_data(data, scene)
    restored = target.get_component_by_type("CameraComponent")
    assert restored.projection_type == "orthographic"
    assert restored.pixel_perfect
    assert (restored.logical_width, restored.logical_height) == (319, 181)
    assert restored.pixels_per_unit == 24.0


@pytest.mark.parametrize("import_order", ["before", "after"])
def test_editor_camera_registration_with_player_bootstrap(import_order):
    result = subprocess.run(
        [sys.executable, "-I", "-c", textwrap.dedent("""
            import sys

            early = sys.argv[1] == "before"
            if early:
                from termin.editor._editor_native import EditorCameraComponent
            from termin.bootstrap import bootstrap_player, shutdown_player
            from termin.scene import TcScene

            bootstrap_player()
            try:
                if early:
                    EditorCameraComponent.register_type()
                else:
                    from termin.editor._editor_native import EditorCameraComponent
                scene = TcScene.create("editor-registration")
                entity = scene.create_entity("camera")
                entity.add_component_by_name("EditorCameraComponent")
                assert isinstance(
                    entity.get_component_by_type("EditorCameraComponent"),
                    EditorCameraComponent,
                )
                scene.destroy()
            finally:
                shutdown_player()
        """), import_order],
        capture_output=True,
        text=True,
    )
    assert result.returncode == 0, result.stderr
    assert "missing parent" not in result.stderr
    assert "failed to commit EditorCameraComponent" not in result.stderr

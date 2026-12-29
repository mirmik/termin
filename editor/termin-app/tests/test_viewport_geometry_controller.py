from unittest.mock import Mock, call

import pytest

from termin.editor_core.viewport_geometry_controller import ViewportGeometryController
from termin.geombase import Pose3, Quat, Ray3, Rect2, Vec3
from termin.gui_native import Rect
from termin.render_components import CameraComponent


def _controller(camera, *, width=640, scene_tree=None):
    return ViewportGeometryController(
        get_camera=lambda: camera,
        get_viewport_widget=lambda: Rect(100, 50, width, 480),
        get_interaction_system=lambda: None,
        get_editor_display=lambda: None,
        get_scene_tree_controller=lambda: scene_tree,
    )


def test_viewport_geometry_routes_project_glb_drop_to_scene_operations():
    tree = Mock()
    controller = _controller(None, scene_tree=tree)
    assert controller.drop_project_file("/project/model.glb", ".GLB", 20, 30)
    assert not controller.drop_project_file("/project/albedo.png", ".png", 20, 30)
    assert tree.operations.mock_calls == [call.drop_glb("/project/model.glb", None, world_position=Vec3.zero())]


@pytest.mark.parametrize("extension", [".sprite", ".tilemap"])
def test_planar_asset_drop_uses_work_plane_pose_and_local_pointer_coordinates(editor_scene, extension):
    eye = editor_scene.create_entity("Eye")
    eye.add_component_by_name("EditorCameraComponent")
    eye.add_component_by_name("OrbitCameraController")
    camera = eye.get_component_by_type("EditorCameraComponent")
    plane = Pose3(Quat.from_axis_angle(Vec3.unit_x(), -0.75), Vec3(4, 5, 6))
    assert camera.set_work_plane(plane)
    expected = plane.transform_point(Vec3(1, 0, 2))
    screen = camera.try_project_world_point(expected, Rect2(0, 0, 640, 480)).screen
    tree = Mock()
    drop = tree.operations.drop_sprite if extension == ".sprite" else tree.operations.drop_tile_map
    drop.return_value = True
    controller = _controller(camera, scene_tree=tree)
    path = f"/project/probe{extension}"
    assert controller.drop_project_file(path, extension.upper(), screen.x + 100, screen.y + 50)
    drop.assert_called_once()
    actual_path, pose = drop.call_args.args
    assert actual_path == path
    assert (pose.lin - expected).norm() < 1e-9
    assert (pose.up_in_global() - plane.up_in_global()).norm() < 1e-9


def test_world_projection_and_ray_round_trip_in_viewport_coordinates(scene):
    camera = CameraComponent()
    scene.create_entity("Eye").add_component(camera)
    camera.aspect = 4 / 3
    controller = _controller(camera)
    ray = controller.world_ray_from_viewport_point(12, 34)
    assert isinstance(ray, Ray3)
    point = controller.world_point_on_plane(12, 34, Vec3(0, 5, 0), Vec3.unit_y())
    assert point.y == pytest.approx(5)
    assert (point - ray.origin).cross(ray.direction).norm() < 1e-9
    assert controller.project_world_point_to_viewport(point) == pytest.approx((12, 34))

    collapsed = _controller(camera, width=0)
    assert collapsed.world_ray_from_viewport_point(12, 34) is None
    assert collapsed.project_world_point_to_viewport(point) is None


def test_viewport_geometry_does_not_hide_camera_api_regressions():
    camera = Mock()
    camera.try_screen_point_to_ray.side_effect = AttributeError("camera binding regression")
    with pytest.raises(AttributeError, match="camera binding regression"):
        _controller(camera).world_ray_from_viewport_point(12, 34)


@pytest.mark.parametrize(("direction", "origin", "normal"), [
    pytest.param(Vec3.unit_x(), Vec3.zero(), Vec3.unit_z(), id="parallel"),
    pytest.param(Vec3.unit_z(), Vec3.zero(), Vec3.unit_z(), id="behind"),
    pytest.param(-Vec3.unit_z(), Vec3.zero(), Vec3.zero(), id="zero-normal"),
    pytest.param(-Vec3.unit_z(), Vec3(0, 0, float("nan")), Vec3.unit_z(), id="nonfinite-plane"),
])
def test_viewport_geometry_plane_pick_rejects_checked_misses(direction, origin, normal):
    camera = Mock()
    camera.try_screen_point_to_ray.return_value = Ray3(Vec3.unit_z(), direction)
    assert _controller(camera).world_point_on_plane(12, 34, origin, normal) is None


@pytest.mark.parametrize("axis", [Vec3.unit_x(), Vec3(float("nan"), 0, 0)], ids=["parallel", "nonfinite"])
def test_degenerate_entity_plane_is_rejected_before_projection(axis):
    camera, entity = Mock(), Mock()
    entity.transform.global_position = Vec3.zero()
    entity.transform.transform_vector.return_value = axis
    assert _controller(camera).world_point_on_entity_local_oxy_plane(12, 34, entity) is None
    camera.try_screen_point_to_ray.assert_not_called()

import json
from unittest.mock import Mock, call

import pytest

from termin.editor_core.editor_camera import EditorCameraManager
from termin.editor_core.editor_camera_ui_controller import EditorCameraUIController
from termin.geombase import Pose3, Quat, Vec3
from termin.render_framework import RenderPipeline
from termin.render_passes import ColorPass


def test_controller_applies_toggles_and_resyncs_after_runtime_rebind(scene, viewport_display):
    entity = scene.create_entity("camera")
    entity.add_component_by_name("CameraComponent")
    camera = entity.get_component_by_type("CameraComponent")
    viewport, = viewport_display.viewports
    camera.add_viewport(viewport)
    passes = [ColorPass(pass_name=name) for name in ("Color", "Transparent")]
    pipeline = RenderPipeline("camera", _init_passes=passes)
    viewport.render_target.pipeline = pipeline
    controller = EditorCameraUIController()
    gizmo, render = Mock(), Mock()
    try:
        assert controller.bind_runtime(camera=camera, gizmo=gizmo, request_render=render)
        assert camera.projection_type == "perspective"
        gizmo.set_orientation_mode.assert_called_once_with("local")

        controller.toggle_wireframe()
        controller.toggle_projection()
        controller.toggle_gizmo_orientation()
        assert all(p.wireframe for p in passes)
        assert camera.projection_type == "orthographic"
        assert gizmo.set_orientation_mode.call_args_list == [call("local"), call("world")]
        assert render.call_count == 3

        controller.unbind_runtime()
        camera.projection_type = "perspective"
        for render_pass in passes:
            render_pass.wireframe = False
        new_gizmo = Mock()
        render.reset_mock()
        assert controller.bind_runtime(camera=camera, gizmo=new_gizmo, request_render=render)
        assert all(p.wireframe for p in passes)
        assert camera.projection_type == "orthographic"
        new_gizmo.set_orientation_mode.assert_called_once_with("world")
        render.assert_not_called()
    finally:
        controller.unbind_runtime()
        camera.remove_viewport(viewport)
        viewport.render_target.pipeline = None
        pipeline.destroy()


@pytest.fixture
def camera_rig(editor_scene):
    render = Mock()
    manager = EditorCameraManager(editor_scene, request_render=render)
    yield manager, render
    manager.detach_from_scene()


def test_legacy_camera_and_overlay_state_migrate_to_editor_camera(camera_rig):
    manager, _ = camera_rig
    camera = manager.camera
    entity = camera.entity
    controller = entity.get_component(EditorCameraUIController)
    assert isinstance(controller, EditorCameraUIController)
    controller_id = entity.get_tc_component("EditorCameraUIController").source_id
    manager.set_camera_data({"editor_entities": {
        "camera": [{"source_id": "stable-camera-id", "type": "CameraComponent", "data": {"near_clip": 0.25}}],
        "editor_ui": [{"type": "EditorCameraUIController", "data": {"ortho_enabled": True}}],
    }})

    assert entity.get_tc_component("EditorCameraComponent").source_id == "stable-camera-id"
    assert camera.near_clip == pytest.approx(0.25)
    assert camera.projection_type == "orthographic"
    assert controller.ortho_enabled
    assert entity.get_tc_component("EditorCameraUIController").source_id == controller_id


def test_editor_camera_restores_component_ids_and_axis_projection(camera_rig, editor_scene):
    manager, render = camera_rig
    camera = manager.camera
    camera.fov_x = 1.0
    camera.near_clip = 0.2
    camera.enter_axis_view(manager.orbit_controller.radius)
    camera.finish_projection_transition()
    camera.ortho_size *= 1.5
    saved_size = camera.ortho_size

    def component_ids(state):
        return {entry["type"]: entry["source_id"] for entry in state["editor_entities"]["camera"]}

    state = json.loads(json.dumps(manager.get_camera_data()))
    assert state["axis_view"]
    ids = component_ids(state)
    for name in ("EditorCameraComponent", "OrbitCameraController", "EditorCameraUIController"):
        assert ids[name]

    manager.detach_from_scene()
    assert camera.request_render_callback is None
    manager.attach_to_scene(editor_scene)
    manager.set_camera_data(state)
    assert component_ids(manager.get_camera_data()) == ids
    restored = manager.camera
    assert restored.axis_view and not restored.transitioning
    assert restored.navigation_projection_type == "perspective"
    assert restored.ortho_size == pytest.approx(saved_size)
    assert restored.fov_x == pytest.approx(1.0)
    assert restored.near_clip == pytest.approx(0.2)
    render.reset_mock()
    restored.leave_axis_view()
    restored.update(1.0)
    assert restored.projection_type == "perspective"
    render.assert_called()


def test_editor_camera_restores_work_plane_and_scale(camera_rig, editor_scene):
    manager, _ = camera_rig
    plane = Pose3(Quat.from_axis_angle(Vec3.unit_x(), -0.75), Vec3(4.0, 5.0, 6.0))
    assert manager.camera.set_work_plane(plane)
    manager.camera.ortho_size = 3.25
    state = json.loads(json.dumps(manager.get_camera_data()))
    manager.recreate_in_scene(editor_scene)
    manager.set_camera_data(state)
    restored = manager.camera
    assert (restored.work_plane.lin - plane.lin).norm() < 1e-9
    assert (restored.work_plane.up_in_global() - plane.up_in_global()).norm() < 1e-9
    assert restored.ortho_size == 3.25
    assert restored.navigation_projection_type == "perspective"

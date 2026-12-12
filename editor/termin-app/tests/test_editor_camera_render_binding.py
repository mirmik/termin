"""Exercise the editor camera through the actual target and viewport adapters."""

import subprocess
import sys
import textwrap


def test_editor_camera_target_and_picking_use_interpolated_projection():
    subprocess.run([sys.executable, "-c", textwrap.dedent("""
        import gc
        import termin.bootstrap
        termin.bootstrap.bootstrap_player()
        from termin.editor._editor_native import EditorCameraComponent
        from termin.geombase import Rect2, Vec3
        from termin.render_framework import render_target_new
        from termin.scene import Entity, TcScene
        from termin.viewport import Viewport

        scene = TcScene.create("editor-camera-binding")
        entity = Entity(name="editor-camera")
        entity.add_component_by_name("EditorCameraComponent")
        camera = entity.get_component_by_type("EditorCameraComponent")
        assert isinstance(camera, EditorCameraComponent)
        assert entity.scene is None
        camera.aspect = 4.0 / 3.0
        camera.near_clip = 0.1
        camera.far_clip = 100.0
        renders = []
        camera.request_render_callback = lambda: renders.append(True)
        target = render_target_new("editor-camera-binding")
        target.scene = scene
        target.camera = camera
        assert isinstance(target.camera, EditorCameraComponent)
        assert target.camera.c_component_ptr() == camera.c_component_ptr()
        viewport = Viewport("editor-camera-binding", scene, camera,
                            pixel_rect=(0, 0, 800, 600))
        viewport.render_target = target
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
        assert renders and not camera.transitioning
        count = len(renders)
        camera.update(0.1)
        assert len(renders) == count
        camera.request_render_callback = None
        viewport.render_target = None
        viewport.destroy()
        target.camera = None
        target.scene = None
        target.free()
        scene.destroy()
        del camera, entity, scene
        gc.collect()
        termin.bootstrap.shutdown_player()
    """)], check=True)


def test_work_plane_and_pixel_perfect_camera_survive_serialization():
    subprocess.run([sys.executable, "-c", textwrap.dedent("""
        import gc
        import json
        import termin.bootstrap
        termin.bootstrap.bootstrap_player()
        from termin.editor_core.editor_camera import EditorCameraManager
        from termin.geombase import Pose3, Quat, Vec3
        from termin.scene import TcScene

        scene = TcScene.create("2d-camera-roundtrip")
        manager = EditorCameraManager(scene)
        rotation = Quat.from_axis_angle(Vec3.unit_x(), -0.75)
        plane = Pose3(rotation, Vec3(4.0, 5.0, 6.0))
        assert manager.camera.set_work_plane(plane)
        manager.camera.ortho_size = 3.25
        state = json.loads(json.dumps(manager.get_camera_data()))
        manager.recreate_in_scene(scene)
        manager.set_camera_data(state)
        restored_plane = manager.camera.work_plane
        assert restored_plane is not None
        assert (restored_plane.lin - plane.lin).norm() < 1e-9
        assert (restored_plane.up_in_global() - plane.up_in_global()).norm() < 1e-9
        assert manager.camera.ortho_size == 3.25
        assert manager.camera.navigation_projection_type == "perspective"
        manager.detach_from_scene()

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

        scene.destroy()
        del manager, scene, camera, restored, source, target
        gc.collect()
        termin.bootstrap.shutdown_player()
    """)], check=True)


def test_editor_bindings_can_load_before_the_player_publishes_camera_types():
    result = subprocess.run(
        [sys.executable, "-I", "-c", textwrap.dedent("""
            from termin.editor._editor_native import EditorCameraComponent
            from termin.bootstrap import bootstrap_player, shutdown_player
            from termin.scene import TcScene

            bootstrap_player()
            try:
                EditorCameraComponent.register_type()
                scene = TcScene.create("late-editor-registration")
                entity = scene.create_entity("camera")
                entity.add_component_by_name("EditorCameraComponent")
                assert isinstance(
                    entity.get_component_by_type("EditorCameraComponent"),
                    EditorCameraComponent,
                )
                scene.destroy()
            finally:
                shutdown_player()
        """)],
        capture_output=True,
        text=True,
    )
    assert result.returncode == 0, result.stderr
    assert "missing parent" not in result.stderr
    assert "failed to commit EditorCameraComponent" not in result.stderr

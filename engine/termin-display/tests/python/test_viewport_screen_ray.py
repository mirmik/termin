import subprocess
import sys
import textwrap


def test_viewport_screen_ray_preserves_checked_miss_and_unexpected_error_contracts():
    code = textwrap.dedent(
        """
        import gc

        import termin.bootstrap
        from termin.geombase import Rect2, Vec2
        from termin.render_framework import render_target_new
        from termin.scene import ComponentRegistry, PythonComponent, TcScene
        from termin.viewport import Viewport

        termin.bootstrap.bootstrap_player()

        class ProbeCamera(PythonComponent):
            def __init__(self):
                super().__init__()
                self.fail_unexpectedly = False
                self.calls = 0

            def try_screen_point_to_ray(self, screen_point, viewport):
                self.calls += 1
                assert type(screen_point) is Vec2
                assert (screen_point.x, screen_point.y) == (400.0, 300.0)
                assert type(viewport) is Rect2
                assert (viewport.x, viewport.y, viewport.width, viewport.height) == (0.0, 0.0, 800.0, 600.0)
                if self.fail_unexpectedly:
                    raise RuntimeError("camera binding contract failed")
                return None

        registry = ComponentRegistry.instance()
        assert registry.register_python(
            "ProbeCamera",
            ProbeCamera,
            "termin-display-screen-ray-test",
            "CameraComponent",
        )

        scene = TcScene.create("viewport-screen-ray-contract")
        entity = scene.create_entity("camera")
        camera = ProbeCamera()
        entity.add_component(camera)
        target = render_target_new("viewport-screen-ray-contract")
        target.scene = scene
        target.camera = camera
        empty = Viewport("unbound", scene)
        assert empty.render_target is None
        assert empty.screen_point_to_ray(400.0, 300.0) is None
        empty.render_target = target
        assert empty.render_target.index == target.index
        empty.destroy()
        assert target.alive

        for args, kwargs in [
            ((camera,), {}),
            ((), {"camera": camera}),
            ((), {"pipeline": None}),
            ((), {"render_target": camera}),
        ]:
            try:
                Viewport("invalid", scene, *args, **kwargs)
            except TypeError:
                pass
            else:
                raise AssertionError("invalid viewport arguments accepted")

        other = TcScene.create("another-scene")
        try:
            Viewport("wrong-scene", other, render_target=target)
        except ValueError:
            pass
        else:
            raise AssertionError("viewport changed the target's scene")
        other.destroy()
        viewport = Viewport(
            "viewport-screen-ray-contract",
            scene,
            render_target=target,
            pixel_rect=(0, 0, 800, 600),
        )
        assert viewport.screen_point_to_ray(400.0, 300.0) is None
        assert camera.calls == 1
        second_entity = scene.create_entity("second-camera")
        second = ProbeCamera()
        second_entity.add_component(second)
        target.camera = second
        assert viewport.screen_point_to_ray(400.0, 300.0) is None
        assert second.calls == 1 and camera.calls == 1
        target.camera = None
        assert viewport.screen_point_to_ray(400.0, 300.0) is None
        assert second.calls == 1 and camera.calls == 1

        target.camera = camera
        camera.fail_unexpectedly = True
        try:
            viewport.screen_point_to_ray(400.0, 300.0)
        except RuntimeError as error:
            assert "camera binding contract failed" in str(error)
        else:
            raise AssertionError("viewport adapter suppressed an unexpected camera exception")

        viewport.render_target = None
        assert viewport.render_target is None
        assert viewport.screen_point_to_ray(400.0, 300.0) is None
        viewport.render_target = target
        target.camera = None
        target.scene = None
        target.free()
        assert viewport.render_target is None
        try:
            viewport.render_target = target
        except ValueError:
            pass
        else:
            raise AssertionError("freed target accepted")
        viewport.destroy()
        scene.destroy()
        del second, second_entity, args, kwargs, other
        del camera
        del entity
        del scene
        gc.collect()
        assert registry.unregister_python("ProbeCamera")
        termin.bootstrap.shutdown_player()
        """
    )

    subprocess.run([sys.executable, "-c", code], check=True)

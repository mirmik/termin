"""Render the SDK's HomogeneousFog graph with and without scattering, offscreen."""

import argparse
import os
from contextlib import ExitStack, contextmanager
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np

from termin.display import Display
from termin.engine import EngineCore
from termin.geombase import Quat, SrgbColor, Vec3
from termin.graphics import backend_is_compiled, configure_default_shader_runtime
from termin.image import write_png_rgba8_file
from termin.player.project_authoring import open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.render import scene_render_state
from termin.render_framework._render_framework_native import render_target_new


def build_scene(builder):
    """Equal spacing and repeated colors make the falloff easy to see."""
    vermilion = (0.95, 0.24, 0.08)
    slate = (0.18, 0.21, 0.27)
    stone = (0.71, 0.68, 0.61)
    for name in ("Cube", "Cylinder", "Sphere"):
        if not builder.asset("mesh", name).ensure_loaded():
            raise RuntimeError(f"Cannot load {name} for the first frame")
    sky = scene_render_state(builder.scene)
    sky.ambient_intensity = 0.35
    sky.ambient_srgb_color = SrgbColor(0.82, 0.9, 1, 1)
    sky.skybox_type = "gradient"
    sky.skybox_top_srgb_color = SrgbColor(0.08, 0.46, 0.75, 1)
    sky.skybox_horizon_srgb_color = SrgbColor(0.99, 0.89, 0.75, 1)
    sky.skybox_top_exponent = 0.48
    sun = builder.sun(direction=(1, 0.55, -0.85), intensity=4, color=(1, 0.87, 0.73))
    light = sun.get_tc_component("LightComponent")
    light.set_field_checked("shadows_map_resolution", 2048)
    light.set_field_checked("cascade_count", 3)
    upright = Quat.from_axis_angle(Vec3(1, 0, 0), np.pi / 2)
    builder.mesh("plain", position=(0, 40, -0.4), scale=(180, 160, 0.5), color=(0.47, 0.55, 0.37))
    for i in range(12):
        x, y = (-1 if i % 2 else 1) * (5.0 + i % 3), 2 + i * 4
        h = 3.0 + (i * 3 % 5) * 0.75
        builder.mesh(f"trunk-{i}", "Cylinder", position=(x, y, h / 2 - 0.2), rotation=upright,
                     scale=(0.42, h, 0.42), color=(0.27, 0.19, 0.16))
        for j, (offset, elevation, width) in enumerate(((-1, -0.5, 3.7), (0.9, 0.3, 3.3), (0, 1, 3.2))):
            builder.mesh(f"crown-{i}-{j}", "Sphere", position=(x + offset, y, h + elevation),
                         scale=(width, width, 1.8), color=(0.16, 0.34 + 0.05 * j, 0.28))
        builder.mesh(f"shrub-{i}", "Sphere", position=(x * 0.72, y - 2, 0),
                     scale=(2.1, 2.8, 1.7), color=(0.55, 0.67, 0.28))
    for i in range(13):
        y = 6 * i
        builder.mesh(f"cap-{i}", position=(0, y, 4.65), scale=(7.1, 0.62, 0.23), color=slate)
        builder.mesh(f"beam-{i}", position=(0, y, 4.36), scale=(6.8, 0.46, 0.36), color=vermilion)
        builder.mesh(f"tie-{i}", position=(0, y, 3.64), scale=(5.8, 0.26, 0.24), color=vermilion)
        builder.mesh(f"key-{i}", position=(0, y, 3.97), scale=(0.52, 0.24, 0.46), color=slate)
        for side in (-1, 1):
            x = side * 2.15
            builder.mesh(f"post-{i}-{side}", "Cylinder", position=(x, y, 2.1),
                         scale=(0.5, 4.2, 0.5), rotation=upright, color=vermilion)
            builder.mesh(f"foot-{i}-{side}", "Cylinder", position=(x, y, 0.23),
                         scale=(0.62, 0.76, 0.62), rotation=upright, color=slate)
            builder.mesh(f"kerb-{i}-{side}", position=(side * 1.7, y, 0),
                         scale=(0.16, 5.94, 0.35), color=stone)
    for i in range(42):
        builder.mesh(f"slab-{i}", position=(0, 2 * i - 8, -0.1), scale=(3.25, 1.97, 0.2), color=stone)
    eye = Vec3(-0.88, -8.6, 1.55)
    camera = builder.entity("eye", position=eye.tolist(),
                            rotation=Quat.look_rotation(Vec3(0, 10, 2.05) - eye, Vec3(0, 0, 1)))
    return builder.component(camera, "CameraComponent", fov_mode="FixVertical", fov_y_degrees=46,
                             near_clip=0.1, far_clip=150.0).to_python()


@contextmanager
def offscreen(width, height, setup=build_scene):
    """Create a transient source project backed entirely by the installed stdlib."""
    with ExitStack() as cleanup:
        root = Path(cleanup.enter_context(TemporaryDirectory()))
        project_file = root / "Fog.terminproj"
        project_file.write_text('{"name": "Fog", "version": 1}', encoding="utf-8")
        project = cleanup.enter_context(open_authoring_project(project_file))
        engine = EngineCore()
        cleanup.callback(engine.shutdown)
        manager = engine.rendering_manager
        renderer = manager.render_engine
        if not configure_default_shader_runtime("homogeneous-fog"):
            raise RuntimeError("Shader runtime unavailable")
        renderer.ensure_tgfx2()
        device, ctx = renderer.tgfx2_device, renderer.tgfx2_ctx
        if device is None:
            raise RuntimeError("Offscreen device unavailable")
        builder = SceneBuilder(project, scene_uuid="homogeneous-fog-example")
        cleanup.callback(project.scene_manager.close_scene, builder.key)
        camera = setup(builder)
        # A setup can save and reopen the scene under the same key.
        scene = project.scene_manager.get_scene(builder.key)
        display = Display.offscreen(device, width, height, name="Fog", editor_only=True)
        cleanup.callback(display.destroy)
        manager.add_editor_display(display)
        cleanup.callback(manager.remove_editor_display, display)
        target = render_target_new("Fog")
        cleanup.callback(target.free)
        target.scene = scene
        target.camera = camera
        target.dynamic_resolution = True
        target.locked = True

        def unlock():
            target.locked = False

        cleanup.callback(unlock)
        viewport = display.create_viewport(scene=scene, camera=camera)
        cleanup.callback(display.remove_viewport, viewport)
        cleanup.callback(camera.remove_viewport, viewport)
        viewport.render_target = target
        if not manager.register_viewport_attachment(display, viewport, False):
            raise RuntimeError("Cannot attach viewport")
        cleanup.callback(manager.unregister_viewport_attachment, viewport)
        cleanup.callback(manager.detach_scene_full, scene)
        manager.attach_scene_full(scene)

        def frame(pipeline, *, timings=None, readback=True):
            target.pipeline = pipeline
            ctx.begin_frame()
            try:
                if timings is not None:
                    ctx.begin_gpu_pass_capture()
                manager.render_all()
            finally:
                ctx.end_frame()
            if timings is not None:
                timings.extend(ctx.read_gpu_pass_timings())
            else:
                device.wait_idle()
            if not readback:
                return None
            pixels = np.empty((height, width, 4), dtype=np.float32)
            if not device.read_texture_rgba_float(display.color_tex, pixels):
                raise RuntimeError("Cannot read the offscreen display")
            return pixels

        frame.adapter = (device.adapter_name, device.adapter_driver, device.software_adapter)
        yield project.resource_manager, frame


def srgb8(pixels):
    rgba = np.clip(pixels, 0, 1)
    rgb = rgba[..., :3]
    rgb[:] = np.where(rgb <= 0.0031308, 12.92 * rgb, 1.055 * rgb ** (1 / 2.4) - 0.055)
    return np.rint(rgba * 255).astype(np.uint8)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="PNG with clear and foggy views side by side")
    args = parser.parse_args()
    os.environ["TERMIN_BACKEND"] = "vulkan"
    if not backend_is_compiled("vulkan"):
        raise RuntimeError("This example requires a Vulkan SDK")
    with offscreen(800, 640) as (resources, frame):
        pipeline = resources.get_pipeline_asset("HomogeneousFog").pipeline
        try:
            fog = pipeline.get_pass("Fog")
            fog.set_field("fog_enabled", False)
            clear = frame(pipeline)
            fog.set_field("fog_enabled", True)
            mist = frame(pipeline)
            write_png_rgba8_file(args.output, srgb8(np.hstack((clear, mist))))
        finally:
            pipeline.destroy()


if __name__ == "__main__":
    main()

import os
import subprocess
import sys
from contextlib import ExitStack
from pathlib import Path


def _render(cleanup):
    import numpy as np
    from termin.bootstrap import bootstrap_player, shutdown_player
    from termin.display import Display
    from termin.engine import EngineCore, SceneKey, SceneRole, default_scene_extensions
    from termin.geombase import Quat, Vec3
    from termin.graphics import backend_is_compiled, configure_default_shader_runtime
    from termin.graphics._graphics_native import tc_shader_ensure_tgfx2
    from termin.render_components import CameraComponent
    from termin.render_framework import RenderPipeline, ResourceSpec
    from termin.render_framework._render_framework_native import render_target_new
    from termin.render_passes import ColorPass, SkyBoxPass
    from termin.voxels import TcVoxelGrid, voxel_display_shader
    from termin.voxels.grid import VoxelGrid
    from termin_voxel_components.display_component import VoxelDisplayComponent

    if not backend_is_compiled("vulkan"):
        sys.exit(77)
    bootstrap_player()
    cleanup.callback(shutdown_player)
    engine = EngineCore()
    cleanup.callback(engine.shutdown)
    manager = engine.rendering_manager
    renderer = manager.render_engine
    assert configure_default_shader_runtime("voxel-display-test")
    renderer.ensure_tgfx2()
    device = renderer.tgfx2_device
    if device is None:
        sys.exit(77)
    ctx = renderer.tgfx2_ctx
    key = SceneKey("voxel-display", SceneRole.AUTHORING)
    scene = engine.scene_manager.create_scene(key, default_scene_extensions())
    cleanup.callback(engine.scene_manager.close_scene, key)
    data = VoxelGrid(cell_size=1.0, origin=np.zeros(3), name="Grid")
    for z in range(3):
        data.set(0, 0, z, 1)
        data.set(1, 0, z, 2)
        data.set(2, 0, z, 2)
        data.add_surface_normal(2, 0, z, np.array([1., 0., 0.]))
    grid = TcVoxelGrid.declare("voxel-display-test", "Grid")
    assert grid.set_grid(data)
    component = VoxelDisplayComponent()
    component.voxel_grid = grid
    component.color_below = (0, 1, 0, 1)
    component.fill_percent = 100
    # Translate the grid so a world-space slice against local bounds would miss it.
    voxels = scene.create_entity("Voxels")
    offset = Vec3(1, 0, 3)
    voxels.transform.set_global_position(offset)
    voxels.add_component(component)
    component.on_scene_active()

    size = 128
    display = Display.offscreen(device, size, size, name="Voxels", editor_only=True)
    cleanup.callback(display.destroy)
    manager.add_editor_display(display)
    cleanup.callback(manager.remove_editor_display, display)
    entity = scene.create_entity("Camera")
    entity.add_component_by_name("CameraComponent")
    camera = entity.get_component(CameraComponent)
    x, y, z = data.voxel_to_world(1, 0, 1)
    entity.transform.set_global_position(Vec3(x, y - 8, z) + offset)
    entity.transform.set_global_orientation(Quat.look_rotation(Vec3(0, 1, 0), Vec3(0, 0, 1)))
    camera.projection_type = "orthographic"
    camera.ortho_size = 2
    camera.near_clip = 0.01
    camera.far_clip = 100
    pipeline = RenderPipeline(
        name="Voxels",
        _init_passes=[
            SkyBoxPass(input_res="empty", output_res="sky", pass_name="Clear"),
            ColorPass(input_res="sky", output_res="color", shadow_res=None,
                      pass_name="Transparent", phase_mark="transparent", sort_mode="far_to_near"),
        ],
        _init_specs=[
            ResourceSpec(resource="empty", format="rgba16f", clear_depth=1.0),
            ResourceSpec(resource="sky", format="rgba16f"),
            ResourceSpec(resource="color", format="rgba16f"),
        ],
    )
    pipeline.set_color_export("color", "display_linear")
    cleanup.callback(pipeline.destroy)
    target = render_target_new("Voxels")
    cleanup.callback(target.free)
    target.scene = scene
    target.camera = camera
    target.pipeline = pipeline
    target.dynamic_resolution = True
    target.locked = True

    def unlock():
        target.locked = False

    cleanup.callback(unlock)
    viewport = display.create_viewport(scene=scene, camera=camera)
    cleanup.callback(display.remove_viewport, viewport)
    cleanup.callback(camera.remove_viewport, viewport)
    viewport.render_target = target
    assert manager.register_viewport_attachment(display, viewport, False)
    cleanup.callback(manager.unregister_viewport_attachment, viewport)
    cleanup.callback(manager.detach_scene_full, scene)
    manager.attach_scene_full(scene)

    def frame():
        ctx.begin_frame()
        try:
            manager.render_all()
        finally:
            ctx.end_frame()
        device.wait_idle()
        pixels = np.empty((size, size, 4), dtype=np.float32)
        assert device.read_texture_rgba_float(display.color_tex, pixels)
        return pixels[:, :, :3]

    shader = voxel_display_shader()
    inputs = shader.contract["vertex_inputs"]
    assert [item["semantic"] for item in inputs] == ["position", "normal", "uv", "color"]
    first = frame()
    # Resolve only after the cold draw so reflection can't mask a planning failure.
    pair = tc_shader_ensure_tgfx2(ctx, shader)
    material = pair.find_resource_binding("material")
    assert [(field["name"], field["offset"]) for field in material["fields"]] == [
        ("u_color_below", 0), ("u_color_above", 16), ("u_color_surface", 32),
        ("u_slice_axis_fill_percent", 48), ("u_bounds_min", 64), ("u_bounds_max", 80),
    ]
    np.testing.assert_array_equal(frame(), first)
    assert shader.contract["vertex_inputs"] == inputs

    # Each pixel sample is at the center of a cell, in rows from +Z to -Z.
    # Columns show ordinary fill, a bare surface and a surface with normal +X.
    centers = first[32::32, 32::32]
    intensity = centers[1, 1, 0]
    assert intensity > 0.1
    colors = np.array([[0, 1, 0], [1, 1, 1], [1, 0.5, 0.5]])
    np.testing.assert_allclose(centers / intensity, np.tile(colors, (3, 1, 1)), atol=0.01)

    component.color_surface = (0, 0, 1, 1)
    tinted = frame()[32::32, 32::32]
    np.testing.assert_allclose(tinted[:, 0], centers[:, 0], atol=0.001)
    np.testing.assert_allclose(tinted[:, 1:], centers[:, 1:] * [0, 0, 1], atol=0.001)

    def visible(axis, percent):
        component.slice_axis = axis
        component.fill_percent = percent
        return np.all(np.abs(frame()[32::32, 32::32] - tinted) < 0.01, axis=2)

    bottom = [[False] * 3, [False] * 3, [True] * 3]
    np.testing.assert_array_equal(visible((0, 0, 1), 28), bottom)
    np.testing.assert_array_equal(visible((0, 0, -1), 28), bottom[::-1])
    diagonal = [[True, True, False], [True, False, False], [False] * 3]
    np.testing.assert_array_equal(visible((1, 0, -1), 40), diagonal)
    np.testing.assert_array_equal(visible((2, 0, -2), 40), diagonal)
    assert not visible((0, 0, 0), 40).any()
    assert visible((0, 0, 0), 50).all()


def test_voxel_display_first_frame_colors_and_slices(tmp_path):
    import pytest

    result = subprocess.run(
        [sys.executable, "-B", str(Path(__file__).resolve())],
        env={**os.environ, "TERMIN_BACKEND": "vulkan", "XDG_CACHE_HOME": str(tmp_path)},
        capture_output=True, text=True, timeout=60, check=False,
    )
    if result.returncode == 77:
        pytest.skip("Offscreen Vulkan device unavailable")
    assert result.returncode == 0, result.stdout + result.stderr


if __name__ == "__main__":
    with ExitStack() as cleanup:
        _render(cleanup)

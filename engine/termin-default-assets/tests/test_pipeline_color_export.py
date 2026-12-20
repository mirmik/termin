"""A graph without viewport frames must still publish its offscreen color."""

import json
import os
import subprocess
import sys
from contextlib import ExitStack
from pathlib import Path

import pytest


def _graph(direct):
    output = (
        {"type": "RenderTargetInput", "node_type": "render_target_input"}
        if direct else
        {"type": "FBO", "node_type": "resource", "name": "intermediate",
         "params": {"format": "rgba16f", "has_depth": False}}
    )
    return {
        "uuid": f"snapshot-{direct}",
        "execution_model": "single_view",
        "nodes": [
            {"type": "FBO", "node_type": "resource", "name": "empty", "params": {"format": "rgba16f"}},
            {"type": "SkyBoxPass", "name": "Sky"},
            output,
            {"type": "ColorGradingPass", "name": "Grade", "params": {"method": 2, "lift": [0.125, 0.25, 0.375]}},
            {"type": "PipelineOutput", "node_type": "pipeline_output", "params": {"color_content": "display_linear"}},
        ],
        "connections": [
            {"from_node": 0, "from_socket": "fbo", "to_node": 1, "to_socket": "input_res"},
            {"from_node": 1, "from_socket": "output_res", "to_node": 3, "to_socket": "input_res"},
            {"from_node": 2, "from_socket": "color" if direct else "fbo", "to_node": 3, "to_socket": "output_res_target"},
            {"from_node": 3, "from_socket": "output_res", "to_node": 4, "to_socket": "color"},
        ],
    }


def _render(root, stack):
    import numpy as np
    from termin.bootstrap import bootstrap_player, shutdown_player
    from termin.default_assets.render.pipeline_plugin import PipelineImportPlugin
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin.engine import EngineCore, SceneKey, SceneRole, default_scene_extensions
    from termin.graphics import Tgfx2PixelFormat, configure_default_shader_runtime
    from termin.render_framework import RenderTargetContext
    from termin.render_framework._render_framework_native import Rect2i, RenderCamera

    bootstrap_player()
    stack.callback(shutdown_player)
    if os.environ["TERMIN_BACKEND"] == "opengl":
        from termin.display.window import WindowedGraphicsSession
        session = WindowedGraphicsSession.create_native()
        stack.callback(session.close)
    else:
        session = None
    engine = EngineCore()
    stack.callback(engine.shutdown)
    renderer = engine.rendering_manager.render_engine
    assert configure_default_shader_runtime("pipeline-export-test")
    if session is not None:
        renderer.set_graphics_host(session.graphics)
    renderer.ensure_tgfx2()
    ctx, device = renderer.tgfx2_ctx, renderer.tgfx2_device
    key = SceneKey("snapshot", SceneRole.AUTHORING)
    scene = engine.scene_manager.create_scene(key, default_scene_extensions())
    stack.callback(engine.scene_manager.close_scene, key)
    manager = DefaultResourceManager()
    stack.callback(manager.clear_runtime_state)

    def capture(direct):
        path = root / f"snapshot-{direct}.pipeline"
        path.write_text(json.dumps(_graph(direct)), encoding="utf-8")
        manager.register_file(PipelineImportPlugin().preload(str(path)))
        pipeline = manager.get_pipeline(path.stem)
        stack.callback(pipeline.destroy)
        assert pipeline.color_exports == [{
            "resource": pipeline.get_pass("Grade").get_field("output_res"),
            "viewport_name": "",
            "color_content": "display_linear",
        }]
        target = RenderTargetContext()
        target.name = "snapshot"
        target.clear_color_enabled = True
        target.view = RenderCamera()
        target.render_rect = Rect2i(0, 0, 16, 8)
        target.output_color_tex = ctx.create_color_attachment(16, 8, Tgfx2PixelFormat.RGBA16F)
        stack.callback(ctx.destroy_texture, target.output_color_tex)
        target.output_depth_tex = ctx.create_depth_attachment(16, 8)
        stack.callback(ctx.destroy_texture, target.output_depth_tex)
        renderer.render_scene_pipeline_offscreen(pipeline, scene, {target.name: target}, target.name)
        device.wait_idle()
        pixels = np.empty((8, 16, 4), np.float32)
        assert device.read_texture_rgba_float(target.output_color_tex, pixels)
        assert np.isfinite(pixels).all() and pixels[..., :3].min() > 0.1
        return pixels

    np.testing.assert_allclose(capture(False), capture(True), rtol=0.001, atol=0.001)


@pytest.mark.parametrize("backend", ["vulkan", pytest.param("opengl", marks=pytest.mark.full)])
def test_offscreen_color_export(tmp_path, backend):
    from termin.graphics import backend_is_compiled

    if not backend_is_compiled(backend):
        pytest.skip(f"{backend} not compiled")
    command = [sys.executable]
    if "TERMIN_PYTHON_OVERLAY" in os.environ:
        command.extend(["--termin-overlay", os.environ["TERMIN_PYTHON_OVERLAY"]])
    result = subprocess.run(
        [*command, str(Path(__file__).resolve()), str(tmp_path)],
        env={**os.environ, "TERMIN_BACKEND": backend, "XDG_CACHE_HOME": str(tmp_path)},
        capture_output=True, text=True, timeout=60, check=False,
    )
    assert result.returncode == 0, result.stdout + result.stderr


if __name__ == "__main__":
    with ExitStack() as cleanup:
        _render(Path(sys.argv[1]), cleanup)

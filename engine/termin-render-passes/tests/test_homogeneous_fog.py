"""Exercise the installed graph, its hot reload and the complete display path."""

import os
import runpy
import subprocess
import sys
from contextlib import ExitStack
from pathlib import Path


def _check_graph():
    import numpy as np
    from termin.graphics import backend_is_compiled
    from termin.render_framework import RenderPipeline
    from termin.stdlib import stdlib_root

    if not backend_is_compiled("vulkan"):
        sys.exit(77)
    example = Path(__file__).resolve().parents[3] / "examples/atmosphere/render.py"
    offscreen = runpy.run_path(str(example))["offscreen"]
    with offscreen(200, 160) as (resources, frame), ExitStack() as cleanup:
        asset = resources.get_pipeline_asset("HomogeneousFog")
        pipeline = asset.pipeline
        cleanup.callback(pipeline.destroy)
        version = asset.canonical_resource.version
        fog = pipeline.get_pass("Fog")
        depth = pipeline.get_pass("Linear Inverse Depth")
        assert depth.get_field("depth_encoding") == "linear_inverse"
        assert fog.get_field("linear_depth_res") == depth.get_field("output_res")
        specs = {spec["name"]: spec for spec in asset.canonical_resource.resources}
        assert specs[depth.get_field("input_res")]["format"] == "r32f"
        assert fog.get_field("fog_enabled")
        original = frame(pipeline)
        assert np.isfinite(original).all()

        # Exposure belongs to a live instance. The second graph still uses
        # the template's neutral grading, even before restoring the first.
        second = asset.pipeline
        cleanup.callback(second.destroy)
        grade = pipeline.get_pass("ColorGrading")
        grade.set_field("exposure_ev", -2.0)
        dark = frame(pipeline)
        assert np.mean(original[..., :3] - dark[..., :3]) > 0.05
        np.testing.assert_array_equal(frame(second), original)
        assert asset.canonical_resource.version == version
        grade.set_field("exposure_ev", 0.0)
        np.testing.assert_array_equal(frame(pipeline), original)

        # Wire Opaque directly into ColorGrading, with no fog or depth draws.
        data = pipeline.serialize()
        data["passes"] = [p for p in data["passes"] if p["type"] not in ("HomogeneousFogPass", "DepthPass")]
        grading = next(p for p in data["passes"] if p["type"] == "ColorGradingPass")
        assert grading["data"]["input_res"] == fog.get_field("output_res")
        grading["data"]["input_res"] = fog.get_field("input_res")
        baseline = RenderPipeline.deserialize(data, resources)
        cleanup.callback(baseline.destroy)
        clear = frame(baseline)
        assert np.ptp(clear[..., :3]) > 0.2
        assert np.mean(np.abs(original[..., :3] - clear[..., :3])) > 0.03
        fog.set_field("fog_enabled", False)
        np.testing.assert_array_equal(frame(pipeline), clear)
        fog.set_field("fog_enabled", True)
        fog.set_field("extinction", 0.0)
        np.testing.assert_array_equal(frame(pipeline), clear)

        # The file watcher ignores unchanged timestamps. Force a real parse
        # and template publication without modifying the installed stdlib.
        assert Path(asset.source_path) == stdlib_root() / "pipelines/HomogeneousFog.pipeline"
        assert asset.reload()
        assert asset.canonical_resource.version > version
        reloaded = asset.pipeline
        cleanup.callback(reloaded.destroy)
        assert reloaded.get_pass("Fog").get_field("extinction") > 0
        assert fog.get_field("extinction") == 0
        np.testing.assert_array_equal(frame(reloaded), original)
        np.testing.assert_array_equal(frame(baseline), clear)


def test_installed_fog_graph_reload_and_bypass(tmp_path):
    import pytest

    result = subprocess.run(
        [sys.executable, "-I", str(Path(__file__).resolve())],
        env={**os.environ, "TERMIN_BACKEND": "vulkan", "XDG_CACHE_HOME": str(tmp_path)},
        capture_output=True, text=True, timeout=90, check=False,
    )
    if result.returncode == 77:
        pytest.skip("Vulkan backend not compiled")
    assert result.returncode == 0, result.stdout + result.stderr


if __name__ == "__main__":
    _check_graph()

import pytest

from termin.editor_core.editor_pipeline import make_editor_pipeline
from termin.geombase import SrgbColor
from termin.render_passes import TONEMAP_ACES, ColorGradingPass


def test_editor_pipeline_publishes_display_linear_color(player_runtime, request):
    pipeline = make_editor_pipeline()
    request.addfinalizer(pipeline.destroy)
    names = [item.pass_name for item in pipeline.passes]
    assert names.index("EnvironmentLighting") < names.index("Color")
    assert pipeline.get_pass_by_name("EnvironmentLighting").to_python().output_res == "environment_lighting"
    assert names.index("Bloom") < names.index("ColorGrading") < names.index("UIWidgets")
    grading = pipeline.get_pass_by_name("ColorGrading").to_python()
    assert isinstance(grading, ColorGradingPass)
    assert grading.method == TONEMAP_ACES and grading.exposure_ev == 0.0
    assert grading.input_res == "color_bloom"
    widgets = pipeline.get_pass_by_name("UIWidgets").to_python()
    assert widgets.input_res == grading.output_res
    assert not widgets.include_scene_entities and widgets.include_internal_entities
    assert "OutputTransform" not in names
    hover = pipeline.get_pass_by_name("HoverHighlight").to_python().color
    assert isinstance(hover, SrgbColor)
    assert tuple(hover) == pytest.approx((0.3, 0.8, 1.0, 1.0))
    assert pipeline.color_exports == [
        {"resource": "color+widgets", "viewport_name": "", "color_content": "display_linear"}
    ]

    # In-place scene-color passes share the initial HDR attachment.
    assert all(spec.format == "rgba16f" for spec in pipeline.pipeline_specs)
    aliases = {
        "empty", "skybox", "color_scene", "color_transparent", "color_world2d",
        "color_editor", "color_editor_debug", "color_editor_debug_transparent",
        "color_debug_geometry", "color_immediate_depth", "color",
    }
    specs = list(pipeline.pipeline_specs)
    for name in ("Skybox", "Color", "Transparent", "EditorColor", "EditorDebug", "EditorDebugTransparent"):
        specs.extend(pipeline.get_pass_by_name(name).to_python().get_resource_specs())
    clears = {tuple(spec.clear_color) for spec in specs if spec.resource in aliases and spec.clear_color is not None}
    assert len(clears) == 1, clears

from termin.bootstrap import bootstrap_player

bootstrap_player()

import pytest

from termin.engine import EngineCore
from termin.render_passes import (
    ColorGradingPass,
    EnvironmentLightingPass,
    ResolvePass,
    UIWidgetPass,
)


@pytest.fixture
def rendering_manager():
    engine = EngineCore()
    try:
        yield engine.rendering_manager
    finally:
        del engine


def test_builtin_default_pipeline_keeps_internal_color_fbos_in_linear_hdr(rendering_manager):
    pipeline = rendering_manager.create_pipeline("Default")

    formats = {spec.resource: spec.format for spec in pipeline.pipeline_specs}
    samples = {spec.resource: spec.samples for spec in pipeline.pipeline_specs}

    assert formats == {
        "empty": "rgba16f",
        "skybox": "rgba16f",
        "color_opaque": "rgba16f",
        "color": "rgba16f",
        "color_world2d": "rgba16f",
        "color_resolved": "rgba16f",
        "color_bloom": "rgba16f",
        "color_tonemapped": "rgba16f",
        "color+widgets": "rgba16f",
    }

    assert samples["empty"] == 4
    assert samples["skybox"] == 4
    assert samples["color_opaque"] == 4
    assert samples["color"] == 4
    assert samples["color_world2d"] == 4
    assert samples["color_resolved"] == 1
    assert pipeline.color_exports == [
        {
            "resource": "color+widgets",
            "viewport_name": "",
            "color_content": "display_linear",
        }
    ]


def test_builtin_default_pipeline_resolves_msaa_before_postfx(rendering_manager):
    pipeline = rendering_manager.create_pipeline("Default")

    pass_types = [frame_pass.type_name for frame_pass in pipeline.passes]
    pass_names = [frame_pass.pass_name for frame_pass in pipeline.passes]

    assert "ResolvePass" in pass_types
    assert "World2DPass" in pass_types
    assert "ColorGradingPass" in pass_types
    assert "OutputTransformPass" not in pass_types
    assert "EnvironmentLightingPass" in pass_types
    assert pass_names.index("EnvironmentLighting") < pass_names.index("Color")
    assert pass_names.index("World2D") < pass_names.index("Resolve")
    assert pass_names.index("Resolve") < pass_names.index("Bloom")
    assert pass_names.index("Bloom") < pass_names.index("ColorGrading")
    assert pass_names.index("ColorGrading") < pass_names.index("UIWidgets")
    environment = next(
        frame_pass for frame_pass in pipeline.passes
        if frame_pass.type_name == "EnvironmentLightingPass"
    )
    assert isinstance(environment.to_python(), EnvironmentLightingPass)


def test_default_grading_is_local_to_each_pipeline_and_precedes_the_hud(rendering_manager):
    first = rendering_manager.create_pipeline("Default")
    second = rendering_manager.create_pipeline("Default")
    grading = first.get_pass("ColorGrading")
    assert isinstance(grading.to_python(), ColorGradingPass)
    assert grading.get_field("input_res") == first.get_pass("Bloom").get_field("output_res")
    assert grading.get_field("output_res") == first.get_pass("UIWidgets").get_field("input_res")
    grading.set_field("exposure_ev", -1.5)
    assert first.get_pass("ColorGrading").to_python().exposure_ev == -1.5
    assert second.get_pass("ColorGrading").get_field("exposure_ev") == 0


def test_builtin_default_pipeline_uses_native_ui_widget_pass_projection(rendering_manager):
    pipeline = rendering_manager.create_pipeline("Default")

    widget_pass = next(
        frame_pass for frame_pass in pipeline.passes
        if frame_pass.type_name == "UIWidgetPass"
    )

    projection = widget_pass.to_python()
    assert isinstance(projection, UIWidgetPass)
    assert projection.font_path == ""
    projection.font_path = "fonts/menu.ttf"
    assert widget_pass.serialize_data()["font_path"] == "fonts/menu.ttf"


def test_resolve_pass_serialized_schema_has_no_strategy():
    frame_pass = ResolvePass()

    with pytest.raises(AttributeError):
        _ = frame_pass.strategy
    assert "strategy" not in frame_pass._tc_pass.serialize_data()

    frame_pass._tc_pass.deserialize_data({"strategy": "average"})

    assert "strategy" not in frame_pass._tc_pass.serialize_data()


def test_rendering_manager_nullable_callbacks_accept_none(rendering_manager):
    rendering_manager.set_display_factory(None)
    rendering_manager.set_pipeline_factory(None)
    rendering_manager.set_display_removed_callback(None)

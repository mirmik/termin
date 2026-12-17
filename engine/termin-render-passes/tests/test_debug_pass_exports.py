from termin.render_passes import ImmediateDepthPass, UnifiedGizmoPass
from termin_render_pass_specs import FRAME_PASS_SPECS


def test_debug_passes_are_public_render_passes() -> None:
    assert ImmediateDepthPass.__module__ == "termin.render_passes.immediate_depth"
    assert UnifiedGizmoPass.__module__ == "termin.render_passes.unified_gizmo"


def test_debug_passes_are_default_frame_pass_specs() -> None:
    assert ("termin.render_passes", "ImmediateDepthPass") in FRAME_PASS_SPECS
    assert ("termin.render_passes", "UnifiedGizmoPass") in FRAME_PASS_SPECS


def test_unified_gizmo_pass_resolves_a_neutral_draw_source() -> None:
    draw_source = object()
    render_pass = UnifiedGizmoPass(draw_source=lambda: draw_source)

    assert render_pass._get_draw_source() is draw_source


def test_named_pass_outputs_survive_factory_creation_and_serialization() -> None:
    from termin.bootstrap import bootstrap_player
    from termin.render_framework import RenderPipeline
    from termin.render_passes import DebugTrianglePass, PresentToScreenPass

    bootstrap_player()
    for cls, output in ((DebugTrianglePass, "triangle_color"), (PresentToScreenPass, "present_color")):
        assert cls.node_outputs == (("output_res", "fbo"),)
        pipeline = RenderPipeline(name="named-output", _init_passes=[cls()])
        try:
            data = pipeline.serialize()
            assert data["targets"] == []
            assert data["passes"][0]["data"]["output_res"] == output
            for fields, expected in (({}, output), ({"output_res": "preview"}, "preview")):
                data["passes"][0]["data"] = fields
                restored = RenderPipeline.deserialize(data, object())
                try:
                    assert restored.get_pass_at(0).serialize_data()["output_res"] == expected
                    assert restored.serialize()["passes"][0]["data"]["output_res"] == expected
                finally:
                    restored.destroy()
        finally:
            pipeline.destroy()


def test_output_is_an_ordinary_resource_in_the_python_allocation_map() -> None:
    from termin.bootstrap import bootstrap_player
    from termin.render_framework import PipelineFrameGraphView, RenderPipeline, tc_resources_allocate_dict
    from termin.render_passes import DebugTrianglePass

    bootstrap_player()
    display = object()
    for name in ("triangle_color", "OUTPUT"):
        pipeline = RenderPipeline(name="allocation-map", _init_passes=[DebugTrianglePass(output_res=name)])
        try:
            with PipelineFrameGraphView(pipeline) as graph:
                resources = tc_resources_allocate_dict(graph._fg_ptr, {}, display, 64, 48)
            assert resources["DISPLAY"] is display
            assert ("OUTPUT" in resources) == (name == "OUTPUT")
            assert resources[name]["canonical"] == name
        finally:
            pipeline.destroy()

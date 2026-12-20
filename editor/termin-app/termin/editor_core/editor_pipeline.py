"""Editor render pipeline factory."""

from termin.render_framework import RenderPipeline
from termin.geombase import SrgbColor


_SCENE_COLORS = ("skybox", "color_scene", "color_transparent", "color_world2d")
_DEBUG_MESH_COLORS = ("color_editor_debug", "color_editor_debug_transparent")


def _scene_passes():
    from termin.render_passes import ColorPass, EnvironmentLightingPass, ShadowPass, SkyBoxPass, World2DPass

    return [
        EnvironmentLightingPass(output_res="environment_lighting", pass_name="EnvironmentLighting"),
        ShadowPass(output_res="shadow_maps", pass_name="Shadow"),
        SkyBoxPass(input_res="empty", output_res="skybox", pass_name="Skybox"),
        ColorPass(
            input_res="skybox",
            output_res="color_scene",
            shadow_res="shadow_maps",
            pass_name="Color",
            phase_mark="opaque",
            sort_mode="near_to_far",
        ),
        ColorPass(
            input_res="color_scene",
            output_res="color_transparent",
            shadow_res="shadow_maps",
            pass_name="Transparent",
            phase_mark="transparent",
            sort_mode="far_to_near",
        ),
        World2DPass(input_res="color_transparent", output_res="color_world2d", pass_name="World2D"),
    ]


def _output_passes(input_res: str):
    from termin.render_passes import BloomPass, ColorGradingPass

    return [
        BloomPass(input_res=input_res, output_res="color_bloom"),
        ColorGradingPass(input_res="color_bloom", output_res="color_tonemapped", pass_name="ColorGrading"),
    ]


def _debug_mesh_passes(input_res: str):
    from termin.render_passes import ColorPass

    return [
        ColorPass(
            input_res=input_res,
            output_res="color_editor_debug",
            shadow_res=None,
            pass_name="EditorDebug",
            phase_mark="editor_debug",
            sort_mode="near_to_far",
        ),
        ColorPass(
            input_res="color_editor_debug",
            output_res="color_editor_debug_transparent",
            shadow_res=None,
            pass_name="EditorDebugTransparent",
            phase_mark="editor_debug_transparent",
            sort_mode="far_to_near",
        ),
    ]


def _color_pipeline(name: str, passes, multisampled, resolved, output: str) -> RenderPipeline:
    from termin.render_framework import ResourceSpec

    # SkyBoxPass owns the neutral clear. Color stays linear through presentation.
    specs = [ResourceSpec(resource="empty", samples=4, format="rgba16f", clear_depth=1.0)]
    specs.extend(ResourceSpec(resource=color, samples=4, format="rgba16f") for color in multisampled)
    specs.extend(ResourceSpec(resource=color, format="rgba16f") for color in resolved)
    pipeline = RenderPipeline(name=name, _init_passes=passes, _init_specs=specs)
    pipeline.set_color_export(output, "display_linear")
    return pipeline


def make_preview_pipeline() -> RenderPipeline:
    """Render the editor's scene color and registered debug geometry."""
    from termin.render_passes import DebugGeometryPass, ResolvePass

    passes = [
        *_scene_passes(),
        *_debug_mesh_passes("color_world2d"),
        DebugGeometryPass(
            input_res="color_editor_debug_transparent",
            output_res="color_debug_geometry",
            pass_name="DebugGeometry",
        ),
        ResolvePass(input_res="color_debug_geometry", output_res="color_resolved", pass_name="Resolve"),
        *_output_passes("color_resolved"),
    ]
    return _color_pipeline(
        "scene preview", passes,
        (*_SCENE_COLORS, *_DEBUG_MESH_COLORS, "color_debug_geometry"),
        ("color_resolved", "color_bloom", "color_tonemapped"),
        "color_tonemapped",
    )


def make_editor_pipeline() -> RenderPipeline:
    """
    Create editor pipeline with gizmo, id pass, and highlight passes.

    Returns:
        RenderPipeline configured for editor use.
    """
    from termin.editor._editor_native import EditorInteractionSystem
    from termin.render_components import DepthPass
    from termin.render_passes import (
        ColorPass,
        DebugGeometryPass,
        HighlightPass,
        IdPass,
        ImmediateDepthPass,
        ResolvePass,
        UIWidgetPass,
        UnifiedGizmoPass,
    )

    def get_overlay_draw_source():
        sys = EditorInteractionSystem.instance()
        return sys if sys else None

    def prepare_gizmo_context(ctx):
        sys = EditorInteractionSystem.instance()
        if sys:
            sys.set_camera_frustum_render_context(
                ctx.scene_services.scene, ctx.render_rect
            )

    def get_selected_pick_id():
        sys = EditorInteractionSystem.instance()
        return sys.selection.selected_pick_id if sys else 0

    def get_hovered_pick_id():
        sys = EditorInteractionSystem.instance()
        return sys.selection.hovered_pick_id if sys else 0

    # MSAA resolve before fullscreen effects
    resolve_pass = ResolvePass(
        input_res="color",
        output_res="color_resolved",
        pass_name="Resolve",
    )

    hover_highlight_pass = HighlightPass(
        get_hovered_pick_id,
        color=SrgbColor(0.3, 0.8, 1.0, 1.0),
        input_res="color_resolved",
        id_res="id",
        output_res="color_hover_highlight",
        pass_name="HoverHighlight",
    )

    selected_highlight_pass = HighlightPass(
        get_selected_pick_id,
        color=SrgbColor(1.0, 0.9, 0.1, 1.0),
        input_res="color_hover_highlight",
        id_res="id",
        output_res="color_highlight",
        pass_name="SelectedHighlight",
    )

    depth_pass = DepthPass(input_res="empty_depth", output_res="depth", pass_name="Depth")

    editor_color_pass = ColorPass(
        input_res="color_world2d",
        output_res="color_editor",
        shadow_res=None,
        pass_name="EditorColor",
        phase_mark="editor",
    )

    immediate_depth_pass = ImmediateDepthPass(
        input_res="color_debug_geometry",
        output_res="color_immediate_depth",
        pass_name="ImmediateDepth",
    )

    debug_geometry_pass = DebugGeometryPass(
        input_res="color_editor_debug_transparent",
        output_res="color_debug_geometry",
        pass_name="DebugGeometry",
    )

    gizmo_pass = UnifiedGizmoPass(
        draw_source=get_overlay_draw_source,
        before_render=prepare_gizmo_context,
        input_res="color_immediate_depth",
        output_res="color",
        pass_name="Gizmo",
    )

    passes = [
        *_scene_passes(),
        editor_color_pass,
        *_debug_mesh_passes("color_editor"),
        debug_geometry_pass,
        immediate_depth_pass,
        gizmo_pass,
        depth_pass,
        IdPass(input_res="empty_id", output_res="id", pass_name="Id"),
        resolve_pass,
        hover_highlight_pass,
        selected_highlight_pass,
        *_output_passes("color_highlight"),
        UIWidgetPass(
            input_res="color_tonemapped",
            output_res="color+widgets",
            include_scene_entities=False,
            include_internal_entities=True,
        ),
    ]

    return _color_pipeline(
        "editor", passes, (),
        (
            *_SCENE_COLORS, "color_editor", *_DEBUG_MESH_COLORS,
            "color_debug_geometry", "color_immediate_depth", "color", "color_resolved",
            "color_hover_highlight", "color_highlight", "color_bloom", "color_tonemapped", "color+widgets",
        ),
        "color+widgets",
    )

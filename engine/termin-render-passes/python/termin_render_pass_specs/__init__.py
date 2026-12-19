"""Lightweight builtin specs owned by termin-render-passes."""

from __future__ import annotations

COMPONENT_SPECS: list[tuple[str, str]] = [("termin.render_passes", "ColorGradingComponent")]

FRAME_PASS_SPECS: list[tuple[str, str]] = [
    ("termin.render_passes", "ColorPass"),
    ("termin.render_passes", "StandardDeferredLightingPass"),
    ("termin.render_passes", "StandardGBufferPass"),
    ("termin.render_passes", "EnvironmentLightingPass"),
    ("termin.render_passes", "SkyBoxPass"),
    ("termin.render_passes", "ShadowPass"),
    ("termin.render_passes", "PresentToScreenPass"),
    ("termin.render_passes", "BlitPass"),
    ("termin.render_passes", "ResolvePass"),
    ("termin.render_passes", "IdPass"),
    ("termin.render_passes", "BloomPass"),
    ("termin.render_passes", "GrayscalePass"),
    ("termin.render_passes", "HomogeneousFogPass"),
    ("termin.render_passes", "AtmospherePass"),
    ("termin.render_passes", "SunlitAtmospherePass"),
    ("termin.render_passes", "CloudShadowPass"),
    ("termin.render_passes", "HighlightPass"),
    ("termin.render_passes", "TonemapPass"),
    ("termin.render_passes", "ColorGradingPass"),
    ("termin.render_passes", "MultiviewColorGradingPass"),
    ("termin.render_passes", "DebugTrianglePass"),
    ("termin.render_passes", "DebugGeometryPass"),
    ("termin.render_passes", "ImmediateDepthPass"),
    ("termin.render_passes", "UnifiedGizmoPass"),
    ("termin.render_passes", "UIWidgetPass"),
    ("termin.render_passes", "World2DPass"),
]

__all__ = ["COMPONENT_SPECS", "FRAME_PASS_SPECS"]

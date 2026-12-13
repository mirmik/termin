"""Lighting primitives shared by rendering pipelines."""

from termin_nanobind.runtime import preload_sdk_libs

preload_sdk_libs()

from termin.lighting._lighting_native import (
    AttenuationCoefficients,
    Light,
    LightSample,
    LightShadowParams,
    LightType,
    ShadowSettings,
    StaticVisibility,
    light_type_from_value,
    lightmap_layout,
    trace_lightmap,
)

__all__ = [
    "AttenuationCoefficients",
    "Light",
    "LightSample",
    "LightShadowParams",
    "LightType",
    "ShadowSettings",
    "StaticVisibility",
    "light_type_from_value",
    "lightmap_layout",
    "trace_lightmap",
]

"""Rendering component classes (CameraComponent, MeshRenderer, light components)."""

from termin_nanobind.runtime import preload_sdk_libs

# Register SDK DLL directories on Windows and share the canonical runtime
# with the other extension modules on POSIX.
preload_sdk_libs("nanobind", "termin_components_render")

from termin.render_components._components_render_native import (
    Camera,
    CameraComponent,
    CameraProjection,
    ColorToDepthPass,
    DepthOnlyPass,
    DepthPass,
    DepthToColorPass,
    LightComponent,
    LightProbeVolume,
    LineRenderer,
    MaterialPass,
    MeshRenderer,
    OrbitCameraController,
    ViewDirection,
    OrthographicCameraComponent,
    PerspectiveCameraComponent,
    NormalPass,
    SkinnedMeshRenderer,
    SpriteAnimationFrame,
    SpriteAnimator2D,
    TcSpriteAnimationClip,
    parse_sprite_animation_clip,
    SpriteRegion,
    SpriteRenderer2D,
    SpriteSampling,
    TcSpriteAsset,
    TcTileMapAsset,
    TcTileSetAsset,
    TileMapRenderer2D,
    parse_tile_map_json,
    parse_tile_set_json,
    WorldTextAnchor,
    WorldTextComponent,
    WorldTextOrientation,
    XrOriginComponent,
    XrDirectGrabInteractorComponent,
    XrGrabInteractableComponent,
    XrRayInteractorComponent,
    XrTrackedPoseComponent,
    XrThumbstickLocomotionComponent,
)
from termin.render_components.camera import CameraController
from termin.render_components.material_pass import get_texture_inputs_for_material


def _mesh_renderer_get_phases_for_mark(self, phase_mark):
    if not (self.cast_shadow if phase_mark == "shadow" else self.visible_in_camera):
        return []
    return sorted(
        [phase for phase in self.get_material().phases if phase.phase_mark == phase_mark],
        key=lambda phase: phase.priority,
    )


# tc_material_phase is owned by termin.materials. Creating phase wrappers from
# this extension module corrupts the Windows heap on teardown, so route through
# TcMaterial's binding instead.
MeshRenderer.get_phases_for_mark = _mesh_renderer_get_phases_for_mark

__all__ = [
    "Camera",
    "CameraComponent",
    "CameraController",
    "CameraProjection",
    "ColorToDepthPass",
    "DepthOnlyPass",
    "DepthPass",
    "DepthToColorPass",
    "LightComponent",
    "LightProbeVolume",
    "LineRenderer",
    "MaterialPass",
    "MeshRenderer",
    "OrbitCameraController",
    "ViewDirection",
    "OrthographicCameraComponent",
    "PerspectiveCameraComponent",
    "NormalPass",
    "SkinnedMeshRenderer",
    "SpriteAnimationFrame",
    "SpriteAnimator2D",
    "TcSpriteAnimationClip",
    "parse_sprite_animation_clip",
    "SpriteRegion",
    "SpriteRenderer2D",
    "SpriteSampling",
    "TcSpriteAsset",
    "TcTileMapAsset",
    "TcTileSetAsset",
    "TileMapRenderer2D",
    "parse_tile_map_json",
    "parse_tile_set_json",
    "WorldTextAnchor",
    "WorldTextComponent",
    "WorldTextOrientation",
    "XrOriginComponent",
    "XrDirectGrabInteractorComponent",
    "XrGrabInteractableComponent",
    "XrRayInteractorComponent",
    "XrTrackedPoseComponent",
    "XrThumbstickLocomotionComponent",
    "get_texture_inputs_for_material",
]

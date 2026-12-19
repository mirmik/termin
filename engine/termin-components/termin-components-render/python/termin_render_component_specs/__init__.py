"""Lightweight builtin specs owned by termin-components-render."""

from __future__ import annotations

COMPONENT_SPECS: list[tuple[str, str]] = [
    ("termin.render_components", "CameraComponent"),
    ("termin.render_components", "CameraController"),
    ("termin.render_components", "OrbitCameraController"),
    ("termin.render_components", "MeshRenderer"),
    ("termin.render_components", "SkinnedMeshRenderer"),
    ("termin.render_components", "LineRenderer"),
    ("termin.render_components", "WorldTextComponent"),
    ("termin.render_components", "SpriteRenderer2D"),
    ("termin.render_components", "SpriteAnimator2D"),
    ("termin.render_components", "LightComponent"),
    ("termin.render_components", "LightProbeVolume"),
    ("termin.render_components", "XrOriginComponent"),
    ("termin.render_components", "XrThumbstickLocomotionComponent"),
    ("termin.render_components", "XrTrackedPoseComponent"),
    ("termin.render_components", "XrGrabInteractableComponent"),
    ("termin.render_components", "XrDirectGrabInteractorComponent"),
    ("termin.render_components", "XrRayInteractorComponent"),
]

FRAME_PASS_SPECS: list[tuple[str, str]] = [
    ("termin.render_components", "DepthPass"),
    ("termin.render_components", "DepthOnlyPass"),
    ("termin.render_components", "DepthToColorPass"),
    ("termin.render_components", "ColorToDepthPass"),
    ("termin.render_components", "NormalPass"),
    ("termin.render_components", "MaterialPass"),
]

__all__ = ["COMPONENT_SPECS", "FRAME_PASS_SPECS"]

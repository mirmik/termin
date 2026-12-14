"""Fit the preview presets and apply exact cameras to a render target."""

from __future__ import annotations

import math

from termin.geombase import AABB, Quat, Vec3

from . import PreviewCamera


_PRESET_OFFSETS = {
    "perspective": (1.0, -1.0, 0.8),
    "top": (0.0, 0.0, 1.0),
    "front": (0.0, -1.0, 0.0),
    "side": (1.0, 0.0, 0.0),
}


def _scene_bounds(scene) -> AABB:
    from termin.mesh.components import MeshComponent
    from termin.render_components import SpriteRenderer2D

    scene_bounds = AABB()
    mesh_bounds = {}
    for entity in scene.get_all_entities():
        if not entity.enabled or not entity.visible:
            continue
        sprite = entity.get_component(SpriteRenderer2D)
        if sprite is not None and sprite.enabled:
            box = sprite.world_bounds
            if box.is_valid() and box.is_finite():
                scene_bounds = scene_bounds.merge(box)
        mesh_component = entity.get_component(MeshComponent)
        renderer = entity.get_tc_component("MeshRenderer")
        if mesh_component is None or not renderer or not renderer.enabled:
            continue
        mesh = mesh_component.get_mesh().mesh
        if mesh is None:
            continue
        key = mesh.version_key
        if key not in mesh_bounds:
            vertices = mesh.vertices
            mesh_bounds[key] = None if vertices is None else AABB(
                Vec3(*vertices.min(axis=0)), Vec3(*vertices.max(axis=0)),
            )
        box = mesh_bounds[key]
        if box is None or not box.is_finite():
            continue
        offset = mesh_component.get_mesh_offset_matrix().to_double()
        transform = entity.transform
        corners = [transform.transform_point(offset.transform_point(point)) for point in box.corners()]
        scene_bounds = scene_bounds.merge(AABB.from_points(corners))
    if not scene_bounds.is_valid() or not scene_bounds.is_finite():
        raise ValueError("supply an explicit preview camera for a scene without frameable geometry")
    return scene_bounds


def fit_camera(scene, preset: str, aspect: float) -> PreviewCamera:
    bounds = _scene_bounds(scene)
    center = bounds.center()
    offset = Vec3(*_PRESET_OFFSETS[preset]).normalized()
    up = Vec3(0, 1, 0) if preset == "top" else Vec3(0, 0, 1)
    orientation = Quat.look_rotation(-offset, up)
    corners = [orientation.inverse_rotate(point - center) for point in bounds.corners()]
    radius = max(bounds.half_size().norm(), 0.01)
    near = radius * 0.01
    half_height = max(max(abs(p.x) / aspect, abs(p.z)) for p in corners) * 1.1
    if preset == "perspective":
        slope = math.tan(math.radians(22.5))
        distance = max(max(abs(p.x) / aspect, abs(p.z)) * 1.1 / slope - p.y for p in corners)
        distance = max(distance, radius + 2.0 * near)
    else:
        distance = radius * 2.0
    return PreviewCamera(
        eye=tuple(center + distance * offset),
        target=tuple(center),
        up=tuple(up),
        projection="perspective" if preset == "perspective" else "orthographic",
        ortho_size=max(half_height, near),
        near_clip=near,
        far_clip=distance + 2.0 * radius,
    )


def apply_camera(component, settings: PreviewCamera) -> None:
    eye = Vec3(*settings.eye)
    forward = Vec3(*settings.target) - eye
    up = Vec3(*settings.up)
    if forward.normalized().cross(up.normalized()).norm() < 1e-8:
        raise ValueError("camera up must not be parallel to the viewing direction")
    transform = component.entity.transform
    transform.set_global_position(eye)
    transform.set_global_orientation(Quat.look_rotation(forward, up))
    component.projection_type = settings.projection
    component.fov_mode = "FixVertical"
    component.fov_y_degrees = settings.fov_y
    component.ortho_size = settings.ortho_size
    component.near_clip = settings.near_clip
    component.far_clip = settings.far_clip

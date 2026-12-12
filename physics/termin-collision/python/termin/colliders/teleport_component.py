"""Teleport component owned by the collision package."""

from __future__ import annotations

from termin.base import Action, MouseButton
from termin.colliders import AttachedCollider
from termin.collision import CollisionWorld
from termin.input import InputComponent, MouseButtonEvent

__all__ = ["TeleportComponent"]


class TeleportComponent(InputComponent):
    """
    Teleport the owning entity to a clicked collider hit point.

    Left mouse press is raycast against the viewport scene. Hits on the owning
    entity are ignored.
    """

    component_category = "Collision"

    def on_mouse_button(self, event: MouseButtonEvent):
        if event.button != MouseButton.LEFT or event.action != Action.PRESS:
            return

        if self.entity is None:
            return

        ray = event.viewport.screen_point_to_ray(event.x, event.y)
        if ray is None:
            return

        scene = event.viewport.scene
        hit = CollisionWorld.from_scene(scene).raycast_closest(ray)
        if not hit.hit():
            return

        collider = hit.collider
        transform = self.entity.transform
        if isinstance(collider, AttachedCollider) and collider.transform() == transform:
            return

        transform.set_global_position(hit.point)

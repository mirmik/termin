from __future__ import annotations

from types import SimpleNamespace

import pytest

from termin.base import Action, MouseButton
from termin.colliders import AttachedCollider, BoxCollider, teleport_component
from termin.colliders.teleport_component import TeleportComponent
from termin.collision import CollisionWorld
from termin.geombase import Ray3, Vec3
from termin.scene import GeneralTransform3


@pytest.mark.parametrize(
    ("origin_x", "expected"),
    [
        (4, (1, 0, 2)),  # Miss
        (1, (1, 0, 2)),  # The nearest hit belongs to the moving entity
        (0, (0, 0, 0.5)),  # Top of the floor
    ],
)
def test_teleport_component_uses_collision_world_from_scene(monkeypatch, origin_x, expected) -> None:
    scene = object()
    owner = GeneralTransform3()
    owner.set_global_position(Vec3(1, 0, 2))
    world = CollisionWorld()
    world.add(AttachedCollider(BoxCollider(Vec3(3, 3, 0.5)), GeneralTransform3()))
    world.add(AttachedCollider(BoxCollider(Vec3(0.25, 0.25, 0.25)), owner))
    calls = []

    def from_scene(actual_scene):
        calls.append(actual_scene)
        return world

    monkeypatch.setattr(teleport_component, "CollisionWorld", SimpleNamespace(from_scene=from_scene))
    ray = Ray3(Vec3(origin_x, 0, 5), Vec3(0, 0, -1))
    event = SimpleNamespace(
        button=MouseButton.LEFT,
        action=Action.PRESS,
        x=42,
        y=77,
        viewport=SimpleNamespace(scene=scene, screen_point_to_ray=lambda x, y: ray),
    )
    component = SimpleNamespace(entity=SimpleNamespace(transform=owner))
    TeleportComponent.on_mouse_button(component, event)

    assert calls == [scene]
    position = owner.global_position
    assert (position.x, position.y, position.z) == expected

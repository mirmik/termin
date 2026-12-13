"""Sample the pixel centres of one of the projects produced by cover.py."""

import argparse
from collections import Counter
import json
from pathlib import Path

from termin.colliders.collider_component import ColliderComponent
from termin.collision import CollisionWorld
from termin.engine import SceneKey, SceneRole
from termin.geombase import Quat, Rect2, Vec2, Vec3
from termin.mesh.components import MeshComponent
from termin.player import open_authoring_project
from termin.project import project_scene_identity
from termin.render_components import CameraComponent
from termin_assets.data_asset import without_implicit_asset_metadata_writes


def measure(scene, view):
    camera = scene.find_entity_by_name("Camera").get_component(CameraComponent)
    eye = Vec3(*view["eye"])
    forward = Vec3(*view["target"]) - eye
    transform = camera.entity.transform
    transform.set_global_position(eye)
    transform.set_global_orientation(Quat.look_rotation(forward, Vec3(0, 0, 1)))
    camera.projection_type = "orthographic"
    camera.fov_mode = "FixVertical"
    camera.ortho_size = view["radius"]
    camera.near_clip, camera.far_clip = .05, 1000
    width, height = view["size"]
    rect = Rect2(0, 0, width, height)

    names = {}
    for part in scene.get_all_entities():
        if part.get_component(MeshComponent) is None:
            continue
        shape = ColliderComponent()
        part.add_component(shape)
        names[shape.attached_collider] = part.name
    if len(names) != 43:
        raise ValueError(f"Expected 43 boxes, found {len(names)}")
    world = CollisionWorld.from_scene(scene)

    visible = set()
    examples = {}
    pairs = Counter()
    seen = 0
    for row in range(height):
        for col in range(width):
            point = Vec2(col + .5, row + .5)
            hits = world.raycast(camera.screen_point_to_ray(point, rect))
            if not hits:
                continue
            seen += 1
            near = tuple(sorted(names[h.collider] for h in hits
                                if h.distance - hits[0].distance <= 1e-10))
            visible.update(near)
            if len(near) > 1:
                pairs[near] += 1
                examples.setdefault(near, (tuple(point), hits[0].distance))

    print(f"{width} × {height}, {seen} hits, {len(visible)} visible boxes")
    print("Behind other boxes:", sorted(set(names.values()) - visible))
    for pair, count in pairs.items():
        point, distance = examples[pair]
        print(*pair, count, "pixel centres, first at", point, "distance", distance)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="Trusted type/ or port/ directory from cover.py")
    root = parser.parse_args().directory.resolve()
    settings = json.loads((root / "view.json").read_text(encoding="utf-8"))
    with without_implicit_asset_metadata_writes(), open_authoring_project(root / "Port.terminproj") as project:
        identity = project_scene_identity(project.project_root, "Port.scene")
        key = SceneKey(identity, SceneRole.AUTHORING)
        room = project.scene_manager.load_scene(key, str(project.project_root / identity))
        if room is None:
            raise RuntimeError(f"Cannot load {identity}")
        measure(room, settings)

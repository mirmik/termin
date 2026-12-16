"""Rebuild City.generated.scene or write a separate proposal for the editor."""

import argparse
from math import pi
from pathlib import Path

from termin.geombase import Quat, Vec3
from termin.player import open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.project.scene_paths import project_scene_identity
from termin.render import scene_render_state
from termin.scene import Entity


PROJECT = Path(__file__).with_name("SceneOverrides.terminproj")
BASE_PATH = "Scenes/City.generated.scene"
BASE_UUID = "7ca8f204-c080-46b4-9c13-4566cecbc3ff"
CITY_UUID = "8fd405d5-de0c-484b-8806-203fc2eb1ecf"
INK = (0.12, 0.21, 0.29)
CREAM = (1.0, 0.91, 0.73)


def house(b, key, x, height, paint):
    root = b.entity(key, position=(x, 1.65, 0))
    b.mesh(f"{key}/walls", parent=root, position=(0, 0, height / 2),
           scale=(2.65, 2.45, height), color=paint)
    b.mesh(f"{key}/cornice", parent=root, position=(0, 0, height),
           scale=(2.84, 2.62, 0.20), color=CREAM)
    b.mesh(f"{key}/roof", parent=root, position=(0, 0, height + 0.15),
           scale=(2.55, 2.32, 0.16), color=INK)
    b.mesh(f"{key}/door", parent=root, position=(-0.68, -1.24, 0.57),
           scale=(0.61, 0.08, 1.14), color=INK)
    b.mesh(f"{key}/shop", parent=root, position=(0.51, -1.24, 0.7),
           scale=(1.16, 0.08, 0.86), color=(0.46, 0.81, 0.89))
    b.mesh(f"{key}/awning", parent=root, position=(0.51, -1.47, 1.28),
           rotation=Quat.from_axis_angle(Vec3(1, 0, 0), 0.3), scale=(1.4, 0.55, 0.09), color=CREAM)
    for side, offset in (("left", -0.68), ("right", 0.68)):
        b.mesh(f"{key}/window-{side}", parent=root, position=(offset, -1.24, height - 0.7),
               scale=(0.69, 0.08, 0.78), color=INK)
    return root


def balcony(project, parent):
    # Keep the original key namespace for both entity UUIDs and component source IDs.
    b = SceneBuilder(project, scene_uuid=CITY_UUID)
    root = b.entity("balcony-mint", position=(-0.6, -1.23, 1.87))

    def part(name, position, scale, color):
        b.mesh(f"balcony-mint/{name}", name=name, parent=root, position=position, scale=scale, color=color)

    part("deck", (0, -0.36, 0), (1.32, 0.75, 0.12), CREAM)
    for side, x in (("west", -0.59), ("middle-west", -0.2), ("middle-east", 0.2), ("east", 0.59)):
        part(f"post-{side}", (x, -0.66, 0.265), (0.055, 0.055, 0.41), INK)
    gold = (1, 0.62, 0.13)
    part("handrail", (0, -0.66, 0.48), (1.28, 0.085, 0.072), gold)
    for side, x in (("west", -0.59), ("east", 0.59)):
        part(f"rail-{side}", (x, -0.31, 0.48), (0.074, 0.63, 0.072), gold)
    part("flowerbox", (0.32, -0.76, 0.29), (0.55, 0.17, 0.16), (0.91, 0.30, 0.22))
    part("leaves", (0.32, -0.76, 0.39), (0.51, 0.145, 0.08), (0.46, 0.79, 0.23))
    placed = Entity.deserialize_hierarchy(root.serialize_hierarchy(), parent.scene, parent)
    if placed is None or placed.uuid != root.uuid:
        raise RuntimeError("Could not place the balcony under house-mint")


def generate(tall, *, without_mint=False, transferred=False, output=None):
    path = BASE_PATH if output is None else project_scene_identity(PROJECT.parent, output)
    with open_authoring_project(PROJECT) as project:
        b = SceneBuilder(project, path, scene_uuid=BASE_UUID)
        b.mesh("sidewalk", position=(0, 1, -0.15), scale=(12, 4.4, 0.30), color=(0.88, 0.80, 0.68))
        b.mesh("road", position=(0, -2.35, -0.19), scale=(12, 2.3, 0.22), color=(0.29, 0.35, 0.42))
        for x in (-5, -3, -1, 1, 3, 5):
            b.mesh(f"stripe/{x}", position=(x, -2.35, -0.07), scale=(1.05, 0.10, 0.02), color=CREAM)

        house(b, "house-coral", -2.9, 2.7, (0.93, 0.38, 0.27))
        if not without_mint:
            mint = house(b, "house-mint", 0, 3.2, (0.24, 0.72, 0.67))
            if transferred:
                balcony(project, mint)
        house(b, "house-gold", 2.9, 2.5, (0.98, 0.68, 0.22))

        upright = Quat.from_axis_angle(Vec3(1, 0, 0), pi / 2)
        tree = b.entity("tree-west", position=(-4.9, -0.26, 0))
        b.mesh("tree/planter", "Cylinder", parent=tree, position=(0, 0, 0.09),
               rotation=upright, scale=(1.05, 0.18, 1.05), color=(0.72, 0.31, 0.21))
        b.mesh("tree/trunk", "Cylinder", parent=tree, position=(0, 0, 0.7),
               rotation=upright, scale=(0.24, 1.4, 0.24), color=(0.49, 0.31, 0.2))
        b.mesh("tree/crown", "Sphere", parent=tree, position=(0, 0, 1.86),
               scale=(1.63, 1.63, 2.02), color=(0.33, 0.66, 0.29))

        # Changing the generator's design leaves the placement key intact.
        size = 1.4 if tall else 1.0
        lamp_x = 1.45 if transferred else (4.9 if tall else 3.0)
        lamp = b.entity("lamp-east", position=(lamp_x, -0.9, 0), scale=(size,) * 3)
        b.mesh("lamp/base", "Cylinder", parent=lamp, position=(0, 0, 0.14),
               rotation=upright, scale=(0.38, 0.28, 0.38), color=INK)
        b.mesh("lamp/pole", "Cylinder", parent=lamp, position=(0, 0, 0.98),
               rotation=upright, scale=(0.13, 1.96, 0.13), color=INK)
        b.mesh("lamp/globe", "Sphere", parent=lamp, position=(0, 0, 2.17),
               scale=(0.57, 0.57, 0.57), color=(1.0, 0.87, 0.43))
        b.mesh("lamp/cap", "Cylinder", parent=lamp, position=(0, 0, 2.43),
               rotation=upright, scale=(0.37, 0.08, 0.37), color=INK)
        b.light("lamp/light", parent=lamp, position=(0, -0.39, 2.15), color=(1, 0.68, 0.32),
                intensity=2.2, range=4, attenuation=(1, 0, 1.5))

        b.sun(direction=(-1, 2, -3), intensity=1.15)
        scene_render_state(b.scene).ambient_intensity = 0.35
        b.camera("Camera", eye=(6, -15, 8), target=(0, 0, 1.1), fov_y=38)
        print(b.save(overwrite=output is None))
        print(f"lamp-east: {lamp.uuid}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tall", action="store_true", help="Move the base lamp east and scale it by 1.4.")
    parser.add_argument("--without-mint", action="store_true", help="Omit the middle house to test a missing parent.")
    parser.add_argument("--transferred", action="store_true", help="Generate the lamp position and the mint balcony.")
    parser.add_argument("--output", help="Write a new .scene file relative to this project instead of replacing the base.")
    args = parser.parse_args()
    generate(args.tall, without_mint=args.without_mint, transferred=args.transferred, output=args.output)

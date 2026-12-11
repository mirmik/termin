"""Причал для урока о камере. Из проекта Harbor запустите termin_python harbor.py 0."""

import argparse
from math import pi
from uuid import UUID, uuid5

from termin.geombase import Quat, SrgbColor, Vec3
from termin.player import open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.render import scene_render_state


def build_scene(project, x):
    """Каждый ракурс получает свой файл и постоянный UUID сцены."""
    path = f"View{x}.scene"
    namespace = UUID("f0c202a0-ac0b-4590-b5ed-de59ae9b71f5")
    b = SceneBuilder(project, path, scene_uuid=str(uuid5(namespace, path)))
    harbor(b)
    b.camera("Camera", eye=(x, -8, 2), target=(0, 0, 2), fov_y=54)
    return b.save()


# Все размеры ниже заданы в единицах сцены, цвета — в sRGB.
IVORY = (1.0, 0.90, 0.69)
RED = (0.87, 0.19, 0.08)
INK = (0.065, 0.16, 0.22)
BLUE = (0.08, 0.37, 0.49)
WOOD = (0.61, 0.34, 0.21)
GOLD = (1.0, 0.69, 0.12)
UPRIGHT = Quat.from_axis_angle(Vec3(1, 0, 0), pi / 2)


def cottage(b):
    house = b.entity("House", position=(0, -2.4, 0))

    def box(key, at, size, color, angle=0):
        b.mesh(key, parent=house, position=at, scale=size, color=color,
               rotation=Quat.from_axis_angle(Vec3(0, 1, 0), angle))

    box("Walls", (0, 0, 1.34), (2.2, 1.8, 1.96), IVORY)
    box("Gable", (0, 0, 2.26), (1.54, 1.79, 1.54), IVORY, pi / 4)
    for sign in (-1, 1):
        box(f"Roof{sign}", (sign * 0.64, 0, 2.76), (1.91, 2.18, 0.16), RED, sign * pi / 4)
        box(f"Column{sign}", (sign * 1.06, -0.02, 1.31), (0.12, 1.85, 1.9), WOOD)
        box(f"Window{sign}", (sign * 0.71, -0.92, 1.52), (0.48, 0.06, 0.63), BLUE)
        box(f"Bar{sign}", (sign * 0.71, -0.96, 1.52), (0.04, 0.04, 0.63), IVORY)
        box(f"Crossbar{sign}", (sign * 0.71, -0.96, 1.52), (0.48, 0.04, 0.04), IVORY)
        box(f"Sill{sign}", (sign * 0.71, -0.96, 1.2), (0.56, 0.12, 0.08), WOOD)
    box("Beam", (0, -0.94, 2.08), (2.18, 0.10, 0.085), WOOD)
    box("Shutter", (1.11, 0, 1.46), (0.05, 0.96, 0.78), BLUE)
    box("SideBar", (1.15, 0, 1.46), (0.06, 0.055, 0.78), IVORY)
    box("SideSill", (1.15, 0, 1.04), (0.2, 1.11, 0.09), WOOD)
    box("Door", (0, -0.93, 1.11), (0.58, 0.1, 1.52), BLUE)
    box("Handle", (0.20, -1.01, 1.07), (0.08, 0.08, 0.08), GOLD)
    box("Chimney", (-0.75, 0.35, 2.96), (0.34, 0.35, 0.88), WOOD)
    box("Cap", (-0.75, 0.35, 3.40), (0.44, 0.45, 0.14), INK)
    b.mesh("RimWindow", "Cylinder", parent=house, position=(0, -0.91, 2.57),
           scale=(0.45, 0.05, 0.45), color=WOOD)
    b.mesh("Porthole", "Cylinder", parent=house, position=(0, -0.92, 2.57),
           scale=(0.36, 0.07, 0.36), color=BLUE)


def lighthouse(b):
    tower = b.entity("Lighthouse", position=(0, 5, 0))
    z = 0
    for name, diameter, height, paint in (
        ("Rock", 3.6, 0.39, (0.34, 0.4, 0.4)), ("Base", 1.7, 0.24, INK),
        ("Lower", 1.35, 0.95, IVORY), ("Stripe", 1.27, 0.84, RED),
        ("Upper", 1.2, 0.94, IVORY), ("Gallery", 1.6, 0.19, INK),
        ("Rim", 1.31, 0.14, RED), ("Lantern", 0.95, 0.72, GOLD),
        ("Lid", 1.39, 0.15, INK), ("Dome", 1.07, 0.24, RED),
        ("Finial", 0.15, 0.4, INK),
    ):
        b.mesh(name, "Cylinder", parent=tower, position=(0, 0, z + height / 2),
               rotation=UPRIGHT, scale=(diameter, height, diameter), color=paint)
        z += height
    for k, height in enumerate((1.17, 2.90)):
        b.mesh(f"Slit{k}", parent=tower, position=(0.12, -0.62, height),
               scale=(0.18, 0.15, 0.31), color=INK)
    for i, x in enumerate((-0.36, 0.36)):
        for j, y in enumerate((-0.36, 0.36)):
            b.mesh(f"Post{i}{j}", parent=tower, position=(x, y, 4.0),
                   scale=(0.08, 0.08, 0.8), color=INK)


def harbor(b):
    cottage(b)
    lighthouse(b)
    b.mesh("Water", position=(0, 10, -0.1), scale=(300, 300, 0.2), color=(0.1, 0.51, 0.59))
    b.mesh("Pier", position=(0, -2.4, 0.25), scale=(3.45, 2.86, 0.26), color=WOOD)
    for i, x in enumerate((-1.55, 1.55)):
        for j, y in enumerate((-3.65, -1.16)):
            b.mesh(f"Pile{i}{j}", "Cylinder", position=(x, y, 0.32), rotation=UPRIGHT,
                   scale=(0.24, 0.86, 0.24), color=INK)
            b.mesh(f"Ring{i}{j}", "Cylinder", position=(x, y, 0.66), rotation=UPRIGHT,
                   scale=(0.25, 0.09, 0.25), color=IVORY)
    for i in range(10):
        b.mesh(f"Board{i}", position=(0, -3.68 + i * 0.284, 0.38),
               scale=(3.47, 0.26, 0.045), color=(0.77, 0.49, 0.29))
    for i, (x, y) in enumerate(((-3.7, 0.8), (3.4, -0.45), (3.9, 6), (-6, 8))):
        b.mesh(f"Buoy{i}", "Sphere", position=(x, y, 0.07), scale=(0.48, 0.48, 0.53), color=RED)
        b.mesh(f"BuoyCap{i}", "Cylinder", position=(x, y, 0.34), rotation=UPRIGHT,
               scale=(0.19, 0.15, 0.19), color=IVORY)
    for i, (x, y, r) in enumerate(((-1.6, 4.8, 0.82), (1.6, 5, 0.98), (1.1, 4.35, 0.57))):
        b.mesh(f"Rock{i}", position=(x, y, 0), scale=(r, r, r), color=(0.43, 0.46, 0.47),
               rotation=Quat.from_axis_angle(Vec3(1, 1, 1), 0.45 + i))
    for i, (x, y, z) in enumerate(
        ((-10, 15, 7), (10, 14, 6), (-19, 17, 6.9), (3.9, 13, 9.5))
    ):
        for j, (dx, dz, w) in enumerate(((0, 0, 4.5), (-0.42, 0.6, 2.25))):
            cloud = b.mesh(f"Cloud{i}{j}", position=(x + dx, y, z + dz),
                           scale=(w, 0.6, 0.6), color=(1, 1, 1))
            cloud.get_tc_component("MeshRenderer").set_field_checked("cast_shadow", False)
    for i in range(48):
        x, y = (i * 3.75) % 17 - 9, (i * 6.7) % 13 - 3.4
        b.mesh(f"Ripple{i}", position=(x, y, 0.015), scale=(0.35 + i % 4 * 0.17, 0.052, 0.015),
               color=(0.46, 0.77, 0.76))
    sun = b.sun(direction=(-2, 1.7, -2.8), intensity=1.1)
    light = sun.get_tc_component("LightComponent")
    light.set_field_checked("shadows_map_resolution", 2048)
    light.set_field_checked("shadows_bias", 0.003)
    sky = scene_render_state(b.scene)
    sky.ambient_intensity = 0.27
    sky.skybox_top_srgb_color = SrgbColor(0.05, 0.61, 0.91, 1)
    sky.skybox_horizon_srgb_color = SrgbColor(0.92, 0.99, 1.0, 1)
    sky.skybox_top_exponent = 0.19


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("x", type=int, help="Положение камеры по X, например 0 или 4")
    args = parser.parse_args()
    with open_authoring_project("Harbor.terminproj") as project:
        try:
            print(build_scene(project, args.x))
        except FileExistsError:
            parser.error(f"View{args.x}.scene уже существует. Откройте её или выберите другое значение X.")

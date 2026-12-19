"""Generate a furnished room for comparing mixed sunlight and a baked reading lamp."""

import argparse
from math import pi
from uuid import NAMESPACE_URL, uuid5

from termin.geombase import Quat, SrgbColor, Vec3
from termin.player import GenerationSession, open_authoring_project
from termin.player.scene_builder import SceneBuilder
from termin.render import scene_render_state
from termin.render_components import MeshRenderer


EYE = (0.82, -5.24, 1.77)
TARGET = (-0.10, 0.55, 1.38)
FOV_Y = 42
BALL = (0.24, -0.40, 0.65)
LAMP = (1.65, 1.50, 1.59)


def generate(project_file, *, no_sun=False, no_lamp=False, detail=False):
    name = "Room" + ("NoSun" if no_sun else "") + ("NoLamp" if no_lamp else "")
    if detail:
        name += "Detail"
    with open_authoring_project(project_file) as project, GenerationSession(project, "generate_room") as gen:
        path = f"Scenes/{name}.scene"
        builder = SceneBuilder(project, gen.output(path), scene_uuid=str(uuid5(NAMESPACE_URL, f"termin/{name}")))
        state = scene_render_state(builder.scene)
        state.skybox_type = "gradient"
        state.skybox_top_srgb_color = SrgbColor(0.39, 0.67, 0.96, 1)
        state.skybox_horizon_srgb_color = SrgbColor(0.89, 0.95, 1, 1)
        state.skybox_bottom_srgb_color = SrgbColor(0.56, 0.73, 0.87, 1)
        state.ambient_srgb_color = SrgbColor(0.81, 0.91, 1, 1)
        state.ambient_intensity = 0.55

        ivory, cream = (0.91, 0.87, 0.78), (0.97, 0.93, 0.85)
        clay, ochre = (0.79, 0.33, 0.19), (0.94, 0.64, 0.22)
        teal, pine = (0.12, 0.49, 0.50), (0.065, 0.28, 0.31)
        oak, walnut, brass = (0.69, 0.49, 0.33), (0.36, 0.20, 0.13), (0.76, 0.52, 0.26)
        upright = Quat.from_axis_angle(Vec3.unit_x(), pi / 2)

        def box(key, xyz, whd, color, **options):
            if detail:
                # Spend texels on the surfaces receiving small shadows.
                if key in ("Rug", "Cabinet top", "Plaster"):
                    options["lightmap_scale"] = 4.0
                elif key == "Camera wall":
                    options["lightmap_scale"] = 0.0
            return builder.mesh(key, position=xyz, scale=whd, color=color, bake_static=True, **options)

        def cylinder(key, xyz, diameter, height, color):
            # The built-in cylinder's axis is local Y.
            return builder.mesh(key, "Cylinder", position=xyz, scale=(diameter, height, diameter),
                                rotation=upright, color=color, bake_static=True)

        # A camera cutaway in a closed room. Only the opening in the west wall admits daylight.
        box("Floor", (0, 0, -0.08), (6.72, 5.22, 0.16), oak)
        box("Ceiling", (0, 0, 3.48), (6.72, 5.22, 0.16), ivory)
        box("Camera wall", (0, -2.53, 1.7), (6.4, 0.16, 3.4), ivory, visible_in_camera=False)
        box("Plaster", (0, 2.53, 1.7), (6.4, 0.16, 3.4), ivory)
        box("Terracotta", (3.28, 0, 1.7), (0.16, 5.22, 3.4), clay)
        box("West lower", (-3.28, 0, 0.31), (0.16, 5.22, 0.62), teal)
        box("West lintel", (-3.28, 0, 3.20), (0.16, 5.22, 0.40), teal)
        for side in (-1, 1):
            box(f"West pier {side}", (-3.28, 2.105 * side, 1.81), (0.16, 1.01, 2.38), teal)
            box(f"Jamb {side}", (-3.17, 1.6 * side, 1.81), (0.17, 0.10, 2.46), cream)
            box(f"Mullion {side}", (-3.19, 0.53 * side, 1.81), (0.09, 0.06, 2.38), cream)
        box("Sill", (-3.11, 0, 0.62), (0.38, 3.45, 0.10), cream)
        box("Window head", (-3.17, 0, 3), (0.17, 3.32, 0.10), cream)
        box("Transom", (-3.19, 0, 2.28), (0.09, 3.20, 0.06), cream)

        # A low two-seat sofa and a framed geometric print on the rear wall.
        for side in (-1, 1):
            for depth in (1.14, 1.94):
                box(f"Sofa foot {side} {depth}", (-1.22 + 1.20 * side, depth, 0.11), (0.10, 0.10, 0.22), walnut)
            box(f"Arm {side}", (-1.22 + 1.35 * side, 1.55, 0.49), (0.19, 1.12, 0.58), pine)
            box(f"Seat {side}", (-1.22 + 0.63 * side, 1.44, 0.42), (1.24, 0.92, 0.23), teal)
            box(f"Back {side}", (-1.22 + 0.63 * side, 1.98, 0.76), (1.24, 0.23, 0.84), teal,
                rotation=Quat.from_axis_angle(Vec3.unit_x(), -0.13))
        box("Sofa rail", (-1.22, 1.55, 0.255), (2.82, 1.03, 0.13), walnut)
        for i, (x, angle, color) in enumerate(((-2.10, 0.21, ochre), (-0.42, -0.20, ivory))):
            box(f"Cushion {i}", (x, 1.71, 0.83), (0.53, 0.16, 0.50), color,
                rotation=Quat.from_axis_angle(Vec3.unit_y(), angle))
        box("Frame", (-1.23, 2.403, 2.18), (1.70, 0.08, 1.44), walnut)
        box("Paper", (-1.23, 2.353, 2.18), (1.59, 0.025, 1.33), cream)
        builder.mesh("Print sun", "Cylinder", position=(-1.43, 2.329, 2.32), scale=(0.80, 0.02, 0.80),
                     color=clay, bake_static=True)
        box("Print sea", (-1.23, 2.305, 1.94), (1.31, 0.04, 0.29), pine)
        box("Print sand", (-1.23, 2.315, 1.72), (1.31, 0.026, 0.09), ochre)

        # Warm oak cabinet, a pile of books and a brass lamp with a frosted globe.
        box("Cabinet plinth", (1.79, 1.86, 0.10), (2.15, 0.70, 0.20), walnut)
        box("Cabinet", (1.79, 1.86, 0.47), (2.40, 0.92, 0.54), walnut)
        box("Cabinet top", (1.79, 1.86, 0.78), (2.46, 1.03, 0.08), oak)
        for i in range(3):
            x = 1.0 + i * 0.79
            box(f"Door {i}", (x, 1.375, 0.465), (0.764, 0.06, 0.50), oak)
            box(f"Handle {i}", (x, 1.32, 0.59), (0.19, 0.065, 0.035), brass)
        for i, color in enumerate((pine, cream, clay)):
            box(f"Book {i}", (2.52, 1.75, 0.865 + 0.09 * i), (0.62 - 0.04 * i, 0.42, 0.09), color,
                rotation=Quat.from_axis_angle(Vec3.unit_z(), -0.09 + 0.11 * i))
        cylinder("Lamp base", (LAMP[0], LAMP[1], 0.86), 0.39, 0.08, brass)
        cylinder("Lamp stem", (LAMP[0], LAMP[1], 1.135), 0.055, 0.47, brass)
        # The globe is a visible receiver only. A closed static shell would trap the point light.
        globe = builder.mesh("Glass", "Sphere", position=LAMP, scale=(0.54,) * 3, color=cream)
        renderer = globe.get_component(MeshRenderer)
        renderer.cast_shadow = False
        if not no_lamp:
            glass = renderer.get_overridden_material()
            glass.set_uniform_srgb_color("u_emission_color", SrgbColor(1, 0.79, 0.50, 1))
            glass.set_uniform_float("u_emission_intensity", 2.6)
            builder.light("Lamp", light_type="point", position=LAMP, color=(1.0, 0.62, 0.30),
                          intensity=8.5, bake_mode="baked", attenuation=(1, 0, 1), range=5.5)
        if not no_sun:
            builder.sun(direction=(1, -0.34, -0.54), intensity=3.6, bake_mode="mixed")

        box("Rug", (-0.02, -0.22, 0.015), (4.38, 2.62, 0.03), ivory)
        for side in (-1, 1):
            for i, color in enumerate((clay, ochre)):
                box(f"Rug stripe {side} {i}", (-0.02 + side * (1.83 + i * 0.13), -0.22, 0.032),
                    (0.075, 2.62, 0.004), color)
        builder.mesh("White sphere", "Sphere", position=BALL, scale=(1.24,) * 3, color=(0.96,) * 3)
        if detail:
            builder.light_probe_volume("Seating area", position=(0, 0.10, 0.95),
                                       size=(4.8, 3.0, 1.9), spacing=0.15, blend_distance=0.45)
        builder.camera("Camera", eye=EYE, target=TARGET, fov_y=FOV_Y)
        builder.save()
        gen.commit()
        return project.project_root / path


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project_file")
    parser.add_argument("--no-sun", action="store_true", help="Omit the mixed sun and its indirect light")
    parser.add_argument("--no-lamp", action="store_true", help="Turn off the point light and the visible bulb")
    parser.add_argument("--detail", action="store_true", help="Add local probes and allocate extra texels near the sofa")
    print(generate(**vars(parser.parse_args())))

"""One opening moving over a stone courtyard. The sun and camera stay still."""

from math import cos, pi, sin

import numpy as np
from termin.geombase import Quat, SrgbColor, Vec3
from termin.image import write_png_rgba8_file
from termin.render import Atmosphere, scene_render_state

from density import flat
from render import offscreen, srgb8


class Court:
    def __call__(self, builder):
        self.state = scene_render_state(builder.scene)
        self.state.ambient_srgb_color = SrgbColor(0.27, 0.43, 0.68, 1)
        self.state.ambient_intensity = 0.085
        self.state.skybox_type = "solid"
        self.state.skybox_srgb_color = SrgbColor(0.17, 0.32, 0.47, 1)
        sun = builder.sun(direction=(0.32, 0.065, -1), color=(1, 0.59, 0.18), intensity=36)
        light = sun.get_tc_component("LightComponent")
        light.set_field_checked("shadows_map_resolution", 1024)
        light.set_field_checked("cascade_count", 2)
        for mesh in ("Cube", "Cylinder", "Sphere"):
            if not builder.asset("mesh", mesh).ensure_loaded():
                raise RuntimeError(f"Missing mesh {mesh}")

        def box(name, p, size, color, rotation=None):
            builder.mesh(name, position=p, scale=size, color=color, rotation=rotation)

        wall, stone = (0.25, 0.36, 0.43), (0.47, 0.51, 0.56)
        upright = Quat.from_axis_angle(Vec3(1, 0, 0), pi / 2)
        box("ground", (0, 0, -0.22), (32, 32, 0.3), wall)
        for i in range(-6, 7):
            for j in range(-5, 6):
                tint = (0.86, 0.94, 0.98, 1.06)[(i * 13 + j * 7) % 4]
                box(f"tile-{i}-{j}", (i + 0.5 * (j % 2), j, -0.06), (0.968, 0.968, 0.12),
                    tuple(value * tint for value in stone))

        # Stairs and a half circle of fluted columns behind the moving spot.
        box("back", (0, 8, 3.8), (28, 0.4, 12), wall)
        for j in range(3):
            box(f"step-{j}", (0, 5 + j * 0.24, j * 0.14), (26, 4, 0.24), stone)
        for i in range(-5, 6):
            a = i * 0.34
            x, y = 6 * sin(a), 5.2 * cos(a)
            for k, (height, diameter, z) in enumerate(((1, 1.25, 0.5), (5, 0.82, 3.5), (0.16, 1, 1.07),
                                                         (0.23, 1.07, 4.93), (0.3, 1.33, 5.2))):
                builder.mesh(f"pillar-{i}-{k}", "Cylinder", position=(x, y, z), rotation=upright,
                             scale=(diameter, height, diameter), color=stone)
            for k, z in enumerate((1.22, 1.32, 4.65)):
                builder.mesh(f"band-{i}-{k}", "Cylinder", position=(x, y, z), rotation=upright,
                             scale=(0.97, 0.065, 0.97), color=(0.63, 0.40, 0.2))
            for k in range(12):
                angle = k * pi / 6
                box(f"ridge-{i}-{k}", (x + 0.405 * cos(angle), y + 0.405 * sin(angle), 3),
                    (0.06, 0.105, 3.7), (0.32, 0.38, 0.42), Quat.from_axis_angle(Vec3(0, 0, 1), angle))
        for side in (-1, 1):
            box(f"side-{side}", (side * 7.3, 3.5, 4), (0.2, 15, 9), wall)
            for j in range(3):
                x = side * (3.4 + j * 0.38)
                box(f"bench-{side}-{j}", (x, -2.4 + j * 1.8, 0.4), (0.95, 1.6, 0.8), wall)
                box(f"trim-{side}-{j}", (x, -2.4 + j * 1.8, 0.8), (1.07, 1.72, 0.12), stone)

            for j in range(2):
                x, y = side * (3.43 - 1.67 * j), -0.6 + j * 4.7
                base = 0.84 if j == 0 else 0.4
                box(f"stand-{side}-{j}", (x, y, base + 0.21), (0.32, 0.32, 0.42), stone)
                box(f"cap-{side}-{j}", (x, y, base + 0.44), (0.42, 0.42, 0.065), (0.39, 0.23, 0.13))
                bulb = builder.mesh(f"orb-{side}-{j}", "Sphere", position=(x, y, base + 0.61),
                                    scale=(0.24, 0.31, 0.31), color=(0.8, 0.46, 0.22))
                material = bulb.get_tc_component("MeshRenderer").to_python().get_overridden_material()
                material.set_uniform_srgb_color("u_emission_color", SrgbColor(1, 0.64, 0.24, 1))
                material.set_uniform_float("u_emission_intensity", 4)
                builder.light(f"lamp-{side}-{j}", position=(x, y, base + 0.75), intensity=5.0, range=4,
                              color=(1, 0.41, 0.13), attenuation=(0.3, 0.6, 1.2))
        builder.light("skylight", position=(-3, -0.5, 5), intensity=9, range=16,
                      color=(0.13, 0.32, 0.5), attenuation=(1, 0, 0.075))
        self.air = Atmosphere()
        self.air.scattering_color = (1, 1, 1)
        flat(self.air.lower, 0, 4.5, 0.12)
        flat(self.air.upper, 4.5, 7.5, 1.9)
        self.air.gap_layers = Atmosphere.UPPER
        self.air.gap.radii = (1.55, 1.36, 4.25)
        self.air.gap.feather = 0.55
        eye = Vec3(0, -8, 2.8)
        entity = builder.entity("eye", position=eye.tolist(),
                                rotation=Quat.look_rotation(Vec3(0, 0, 1.35) - eye, Vec3(0, 0, 1)))
        return builder.component(entity, "CameraComponent", fov_mode="FixVertical", fov_y_degrees=36,
                                 near_clip=0.1, far_clip=36.0).to_python()

    def move(self, offset):
        self.air.gap.center = (offset - 6 * 0.32, -6 * 0.065, 6)
        self.state.atmosphere = self.air


def run(output, frames_per_leg):
    court = Court()
    with offscreen(640, 400, court) as (resources, frame):
        graph = resources.get_pipeline_asset("CloudShadows").pipeline
        try:
            graph.get_pass("Atmosphere").set_field("step_size", 0.08)
            graph.get_pass("Atmosphere").set_field("max_distance", 25)
            node = graph.get_pass("Cloud Shadows")
            node.set_field("size_m", 32)
            node.set_field("resolution", 256)
            node.set_field("light_steps", 64)
            if frames_per_leg:
                (output / "flight").mkdir(exist_ok=True)
            steps = 2 * max(1, frames_per_leg)
            for index in range(steps + 1):
                court.move(2.4 * (2 * index / steps - 1))
                pixels = frame(graph)
                if not np.isfinite(pixels).all():
                    raise RuntimeError(f"Non-finite courtyard frame {index}")
                if index % (steps // 2) == 0:
                    write_png_rgba8_file(output / f"court-{index * 2 // steps}.png", srgb8(pixels))
                if frames_per_leg:
                    write_png_rgba8_file(output / "flight" / f"{index:04d}.png", srgb8(pixels))
        finally:
            graph.destroy()

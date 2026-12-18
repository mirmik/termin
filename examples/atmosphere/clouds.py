"""Fly from clear air through a bank of cloud to the break above a lighthouse."""

import json
from math import cos, pi, sin

import numpy as np
from termin.geombase import Quat, SrgbColor, Vec3
from termin.image import write_png_rgba8_file
from termin.render import Atmosphere, scene_render_mount, scene_render_state

from render import offscreen, srgb8


# World Z is up. The camera climbs through the upper layer along the coast.
ROUTE = (
    ("approach", (-12, -20, 7.5), (-3, 15, 11)),
    ("inside", (-6, -9, 14), (0, 16, 13)),
    ("opening", (-1, -0.8, 15), (4, 16, 14.15)),
    ("above", (15, 0, 26), (-1, 16, 11.6)),
)


def weather():
    air = Atmosphere()
    air.scattering_color = [0.57, 0.74, 0.94]
    air.lower.bottom, air.lower.top = -1, 5.5
    air.lower.feather, air.lower.coverage = 0.70, 0.49
    air.lower.offset, air.lower.velocity = [5, -12], [0.14, 0.38]
    air.lower.noise_scale, air.lower.density = 56, 0.22
    air.upper.bottom, air.upper.top = 10.5, 18.5
    air.upper.feather, air.upper.coverage = 0.72, 0.51
    air.upper.offset, air.upper.velocity = [-3, 24], [-0.71, 0.15]
    air.upper.noise_scale, air.upper.density = 81, 0.13
    air.gap.center = [2, 9, 14.5]
    air.gap.radii = [14, 15, 8]
    air.gap.feather, air.gap_layers = 0.28, Atmosphere.UPPER
    air.local_fog.center = [-14, 12, 5]
    air.local_fog.radii = [6, 8, 7]
    air.local_fog.feather, air.local_density = 0.85, 0.18
    air.time_seconds = 20
    return air


def make_coast(builder):
    stone = (0.25, 0.32, 0.39)
    grass = (0.33, 0.54, 0.36)
    sea = (0.055, 0.38, 0.50)
    scarlet = (0.94, 0.20, 0.09)
    ivory = (0.96, 0.90, 0.74)
    metal = (0.09, 0.14, 0.19)
    amber = (1, 0.75, 0.27)
    for name in ("Cube", "Cylinder"):
        if not builder.asset("mesh", name).ensure_loaded():
            raise RuntimeError(f"Cannot load {name}")

    upright = Quat.from_axis_angle(Vec3(1, 0, 0), pi / 2)

    def column(key, x, y, z, diameter, height, color):
        builder.mesh(key, "Cylinder", position=(x, y, z), rotation=upright,
                     scale=(diameter, height, diameter), color=color)

    def box(key, p, size, color, rotation=None):
        builder.mesh(key, position=p, scale=size, color=color, rotation=rotation)

    box("water", (0, 0, -2.35), (350, 350, 0.5), sea)
    # Basalt stacks break the horizon and make the two heights easy to read.
    stacks = ((2, 16, 7, 12), (-20, 16, 7, 9), (24, 28, 8, 14), (-10, 39, 10, 7),
              (8, 54, 7, 13), (-31, 48, 14, 20), (35, 54, 10, 26), (-18, -4, 4, 5))
    for i, (x, y, top, size) in enumerate(stacks):
        column(f"island-{i}", x, y, (top - 3) / 2, size, top + 3, stone)
        column(f"sod-{i}", x, y, top, size + 0.18, 0.4, grass)
        for j in range(13):
            angle = 2 * pi * j / 13
            height = top + 1.3 - ((j * 17 + i * 7) % 9) * 0.48
            radius = size * (0.48 + 0.025 * ((j + i) % 3))
            center = (x + cos(angle) * radius, y + sin(angle) * radius, height / 2 - 3)
            color = tuple(v * (0.76 + 0.08 * (j % 5)) for v in stone)
            box(f"rock-{i}-{j}", center, (size * 0.25, size * 0.24, height), color,
                Quat.from_axis_angle(Vec3(0, 0, 1), angle))

    # Red and ivory bands are fixed material colors at several different depths.
    for i, (z, diameter, height, color) in enumerate((
        (7.5, 4.3, 0.8, stone), (8.5, 3.8, 1.2, ivory), (10.1, 3.6, 2, scarlet),
        (12.1, 3.35, 2, ivory), (14.1, 3.1, 2, scarlet), (15.8, 2.85, 1.4, ivory),
        (16.6, 4.0, 0.25, metal), (16.85, 2.55, 0.3, scarlet), (17.75, 2.2, 1.6, amber),
        (18.6, 2.95, 0.22, metal), (18.84, 2.6, 0.3, scarlet), (19.15, 2.1, 0.36, scarlet),
        (19.5, 1.48, 0.34, scarlet), (19.78, 0.8, 0.24, metal), (20.55, 0.12, 1.42, metal),
    )):
        column(f"beacon-{i}", 2, 16, z, diameter, height, color)
    for i in range(12):
        angle = pi * i / 6
        dx, dy = cos(angle), sin(angle)
        column(f"frame-{i}", 2 + dx * 1.08, 16 + dy * 1.08, 17.73, 0.11, 1.6, metal)
        column(f"rail-{i}", 2 + dx * 1.9, 16 + dy * 1.9, 17.16, 0.07, 0.92, metal)
        box(f"rim-{i}", (2 + 1.84 * dx, 16 + 1.84 * dy, 17.62), (0.08, 1.04, 0.08), metal,
            Quat.from_axis_angle(Vec3(0, 0, 1), angle))
    for i, (z, depth) in enumerate(((8.13, 1.9), (11.98, 1.67), (15.7, 1.42))):
        box(f"window-{i}", (2, 16 - depth, z), (0.58, 0.13, 1.72 if i == 0 else 0.75), metal)
    box("keeper", (-1.6, 15, 8.28), (3.4, 2.85, 2.15), ivory)
    for side in (-1, 1):
        box(f"roof-{side}", (-1.6, 15 + side * 0.83, 9.79), (3.92, 1.99, 0.16), scarlet,
            Quat.from_axis_angle(Vec3(1, 0, 0), -side * 0.48))
        box(f"pane-{side}", (-1.6 + side * 0.84, 13.55, 8.48), (0.62, 0.13, 0.74), metal)
    box("chimney", (-2.72, 15.4, 10.15), (0.46, 0.46, 1.36), metal)
    box("bridge", (-9, 15, 7.1), (16, 1.9, 0.35), stone)
    for side in (-1, 1):
        box(f"handrail-{side}", (-9, 15 + side * 0.87, 8.18), (16, 0.1, 0.1), scarlet)
        for j in range(14):
            box(f"picket-{side}-{j}", (-16 + j, 15 + side * 0.87, 7.7), (0.07, 0.07, 0.96), metal)
    for i in range(3):
        column(f"pier-{i}", -13 + i * 4, 15, 2.4, 0.88, 9.2, stone)


class Flight:
    def __init__(self, path, sunlit):
        self.path = path
        self.sunlit = sunlit
        self.pipeline = "SunlitAtmosphere" if sunlit else "Atmosphere"

    def __call__(self, builder):
        builder.scene.uuid = "lighthouse-atmosphere"
        state = scene_render_state(builder.scene)
        state.skybox_type = "gradient"
        state.skybox_top_srgb_color = SrgbColor(0.08, 0.34, 0.7, 1)
        state.skybox_horizon_srgb_color = SrgbColor(0.52, 0.74, 0.86, 1)
        state.skybox_top_exponent = 0.44
        state.ambient_intensity = 0.42
        state.ambient_srgb_color = SrgbColor(0.75, 0.88, 1, 1)
        air = weather()
        if self.sunlit:
            air.scattering_color = [0.96, 0.98, 1.0]
            state.ambient_intensity = 0.30
            state.ambient_srgb_color = SrgbColor(0.50, 0.70, 1, 1)
        state.atmosphere = air
        sun = builder.sun(direction=(0.85, 0.32, -0.75), intensity=8.5 if self.sunlit else 4.8,
                          color=(1, 0.84, 0.65))
        light = sun.get_tc_component("LightComponent")
        light.set_field_checked("shadows_map_resolution", 2048)
        light.set_field_checked("cascade_count", 3)
        make_coast(builder)
        _, eye, target = ROUTE[0]
        builder.camera("eye", eye=eye, target=target, fov_y=50)
        mount = scene_render_mount(builder.scene)
        config = mount.render_target_config_at(0)
        config.pipeline_name = self.pipeline
        mount.clear_render_target_configs()
        mount.add_render_target_config(config)

        # Use the saved scene itself for the flight, including the weather,
        # render target and all material overrides. No private game assets.
        manager = builder.project.scene_manager
        expected = builder.scene.serialize()["extensions"]["render_state"]["atmosphere"]
        if not manager.save_scene(builder.key, str(self.path)):
            raise RuntimeError(f"Cannot save {self.path}")
        manager.close_scene(builder.key)
        scene = manager.load_scene(builder.key, str(self.path))
        if scene.serialize()["extensions"]["render_state"]["atmosphere"] != expected:
            raise RuntimeError("Weather changed during the scene round trip")
        self.state = scene_render_state(scene)
        self.eye = scene.find_entity_by_name("eye")
        loaded_mount = scene_render_mount(scene)
        if loaded_mount.render_target_config_at(0).pipeline_name != self.pipeline:
            raise RuntimeError("Atmosphere pipeline not restored")
        # The saved scene keeps its Main display configuration for Play.
        # The flight supplies its own offscreen display for this instance.
        loaded_mount.clear_viewport_configs()
        loaded_mount.clear_render_target_configs()
        return self.eye.get_tc_component("CameraComponent").to_python()

    def move(self, eye, target):
        self.eye.transform.set_global_position(Vec3(*eye))
        self.eye.transform.set_local_rotation(Quat.look_rotation(Vec3(*target) - Vec3(*eye), Vec3(0, 0, 1)))


def sequence(flight, pipeline, frame, output, frames_per_leg):
    directory = output / "flight"
    directory.mkdir(exist_ok=True)
    points = np.array([(eye, target) for _, eye, target in ROUTE], dtype=np.float64)
    # A Catmull-Rom spline interpolates both position and gaze direction.
    # Wind time is fixed so all motion comes from the camera.
    count = (len(points) - 1) * frames_per_leg
    for index in range(count + 1):
        i = min(index // frames_per_leg, len(points) - 2)
        t = index / frames_per_leg - i
        a, b, c, d = points[max(i - 1, 0)], points[i], points[i + 1], points[min(i + 2, len(points) - 1)]
        pose = b + 0.5 * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)))
        flight.move(*pose)
        write_png_rgba8_file(directory / f"{index:04d}.png", srgb8(frame(pipeline)))


def run(output, frames_per_leg=0, sunlit=False):
    flight = Flight((output / "Lighthouse.scene").resolve(), sunlit)
    views = []
    nearby = {}
    with offscreen(640, 400, flight) as (resources, frame):
        pipeline = resources.get_pipeline_asset(flight.pipeline).pipeline
        try:
            node = pipeline.get_pass("Atmosphere")
            distance = node.get_field("max_distance")
            for name, eye, target in ROUTE:
                flight.move(eye, target)
                # Isolate the first 50 cm, independently of any distant cloud.
                node.set_field("max_distance", 0.0)
                clear = frame(pipeline)
                node.set_field("max_distance", 0.5)
                nearby[name] = float(np.mean(np.abs(frame(pipeline)[..., :3] - clear[..., :3])))
                node.set_field("max_distance", distance)
                image = frame(pipeline)
                if not np.isfinite(image).all():
                    raise RuntimeError(f"Invalid frame {name}")
                views.append(image)
                write_png_rgba8_file(output / f"{name}.png", srgb8(image))
            if nearby["inside"] <= 0.001 or max(nearby[key] for key in ("approach", "opening", "above")) > 1e-6:
                raise RuntimeError(f"Unexpected density at the camera: {nearby}")
            paused = frame(pipeline)
            flight.state.atmosphere_time = 83
            later = frame(pipeline)
            flight.state.atmosphere_time = 20
            again = frame(pipeline)
            for check in (paused, again):
                np.testing.assert_allclose(check, views[-1], rtol=0, atol=1e-6, equal_nan=False)
            difference = float(np.mean(np.abs(later[..., :3] - again[..., :3])))
            if not np.isfinite(difference) or difference < 0.005:
                raise RuntimeError("Wind did not change the view")
            write_png_rgba8_file(output / "wind.png", srgb8(later))
            if frames_per_leg:
                sequence(flight, pipeline, frame, output, frames_per_leg)
        finally:
            pipeline.destroy()
    write_png_rgba8_file(output / "clouds.png", srgb8(np.vstack((np.hstack(views[:2]), np.hstack(views[2:])))))
    results = {"paused": float(np.max(np.abs(paused - views[-1]))), "seek": float(np.max(np.abs(again - views[-1]))),
               "motion_mean": difference, "readback": True, "first_half_meter": nearby}
    print("clouds", results, flush=True)
    (output / "clouds.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")

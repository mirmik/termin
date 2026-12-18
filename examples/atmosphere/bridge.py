"""A suspension bridge between two cloud decks. No external scene or model."""

from math import dist

from termin.geombase import Quat, SrgbColor, Vec3
from termin.render import Atmosphere, AtmosphereVolume, scene_render_state


EYE = (-11.5, -35, 19)
TARGET = (1, 1, 16.9)
PARTS = ("lower", "upper", "wall", "ribbon", "glow")


def volume(center, radii, velocity, color, density, feather, *, box=False, emission=(0, 0, 0)):
    v = AtmosphereVolume()
    v.shape = AtmosphereVolume.BOX if box else AtmosphereVolume.ELLIPSOID
    v.region.center, v.region.radii, v.region.feather = center, radii, feather
    v.velocity, v.density, v.scattering_color, v.emission = velocity, density, color, emission
    return v


def weather(omit=(), *, box=True):
    a = Atmosphere()
    a.time_seconds = 20
    a.scattering_color = [0.42, 0.58, 0.79]
    a.lower.bottom, a.lower.top = -370, -88
    a.lower.offset, a.lower.velocity = [30, 144], [-12, 4]
    a.lower.feather, a.lower.coverage = 0.78, 0.43
    a.lower.noise_scale, a.lower.density = 735, 0.0 if "lower" in omit else 0.019
    a.upper.bottom, a.upper.top = 124, 350
    a.upper.offset, a.upper.velocity = [-210, 135], [9, -3]
    a.upper.feather, a.upper.coverage = 0.87, 0.407
    a.upper.noise_scale, a.upper.density = 1080, 0.0 if "upper" in omit else 0.020
    # The ribbon at t=20 has half-height 1.5 m. The orange source below
    # has zero extinction. Only the distant mass changes shape in the A/B.
    local = {
        "wall": volume((246, 390, 36), (133, 44, 154), (-1.1, 0.25, 0), (0.17, 0.35, 0.74), 0.032, 0.69, box=box),
        "ribbon": volume((1, -11, 13), (22, 18, 1.5), (-0.05, 0.05, 0), (0.65, 0.69, 0.76), 0.38, 0.8),
        "glow": volume((-9, 8, 2.4), (13, 14, 9), (0.075, 0, 0.015), (0, 0, 0), 0, 1,
                       emission=(0.26, 0.032, 0.001)),
    }
    a.volumes = [v for name, v in local.items() if name not in omit]
    return a


def bridge(builder):
    if not builder.asset("mesh", "Cube").ensure_loaded():
        raise RuntimeError("Cannot load the bridge mesh")
    steel = (0.11, 0.16, 0.23)
    red = (0.73, 0.24, 0.09)
    cream = (0.88, 0.78, 0.57)

    def bar(name, point, size, color, rotation=None):
        builder.mesh(name, position=point, scale=size, color=color, rotation=rotation)

    def beam(name, a, b, d, color):
        v = Vec3(*b) - Vec3(*a)
        center = [(x + y) / 2 for x, y in zip(a, b, strict=True)]
        bar(name, center, (d, dist(a, b), d), color,
            Quat.look_rotation(v, Vec3(0, 0, 1)))

    bar("road", (0, 77, 9.5), (7.5, 200, 1), steel)
    for i in range(25):
        bar(f"lane-{i}", (0, -19 + i * 8, 10.018), (0.16, 3.9, 0.036), cream)
    for side in (-1, 1):
        x = side * 4
        bar(f"edge-{side}", (x, 77, 9.5), (0.54, 200, 1.32), red)
        bar(f"rail-{side}", (x, 77, 11.48), (0.18, 200, 0.16), cream)
        for i in range(50):
            bar(f"post-{side}-{i}", (x, -23 + i * 4, 10.7), (0.10, 0.10, 1.54), steel)
    for i, y in enumerate((17, 81, 145)):
        for side in (-1, 1):
            x = side * 4.65
            bar(f"leg-{i}-{side}", (x, y, 13), (1.55, 2.45, 41), red)
            bar(f"base-{i}-{side}", (x, y, 4), (2.1, 3.2, 9), steel)
            bar(f"cap-{i}-{side}", (x, y, 33.68), (1.87, 2.77, 0.53), cream)
        # The piers continue into the lower cloud deck.
        bar(f"foot-{i}", (0, y, -7.5), (13.5, 6, 3.8), steel)
        bar(f"collar-{i}", (0, y, -5.6), (14, 6.3, 0.4), cream)
        bar(f"pier-{i}", (0, y, -199), (9.5, 5.2, 382), (0.25, 0.28, 0.33))
        for z in (7, 24, 31):
            bar(f"cross-{i}-{z}", (0, y, z), (9.5, 1.85, 1.17), red)
        for sign in (-1, 1):
            beam(f"brace-{i}-{sign}", (-4 * sign, y, 25), (4 * sign, y, 30), 0.38, red)
    for side in (-1, 1):
        for i in range(9):
            y = -19 + i * 22
            x = side * 3.68
            bar(f"mast-{i}-{side}", (x, y, 12.35), (0.11, 0.11, 4.7), steel)
            bar(f"arm-{i}-{side}", (x - 0.48 * side, y, 14.66), (1.06, 0.12, 0.14), steel)
            bar(f"lamp-{i}-{side}", (x - side, y, 14.54), (0.68, 0.37, 0.16), cream)
    for span in range(4):
        for side in (-1, 1):
            previous = None
            for i in range(17):
                y = -47 + span * 64 + i * 4
                if y < -23 or y > 177:
                    continue
                z = 13.6 + 19.2 * ((i - 8) / 8) ** 2
                point = (side * 4.1, y, z)
                if previous:
                    beam(f"rope-{side}-{span}-{i}", previous, point, 0.22, steel)
                if 0 < i < 16:
                    bar(f"hanger-{side}-{span}-{i}", (side * 4.1, y, (z + 10) / 2), (0.06, 0.06, z - 10), steel)
                previous = point


class Crossing:
    def __call__(self, builder):
        bridge(builder)
        state = self.state = scene_render_state(builder.scene)
        state.skybox_type = "gradient"
        state.skybox_top_srgb_color = SrgbColor(0.06, 0.12, 0.2, 1)
        state.skybox_horizon_srgb_color = SrgbColor(0.61, 0.67, 0.72, 1)
        state.skybox_top_exponent = 0.38
        state.ambient_intensity = 0.27
        state.ambient_srgb_color = SrgbColor(0.56, 0.72, 0.92, 1)
        state.atmosphere = weather()
        sun = builder.sun(direction=(0.63, 0.28, -1), color=(1.0, 0.79, 0.51), intensity=10.4)
        light = sun.get_tc_component("LightComponent")
        light.set_field_checked("shadows_map_resolution", 2048)
        light.set_field_checked("cascade_count", 3)
        self.eye = builder.entity("eye")
        self.move()
        return builder.component(self.eye, "CameraComponent", fov_mode="FixVertical", fov_y_degrees=46,
                                 near_clip=0.1, far_clip=950).to_python()

    def move(self, eye=EYE, target=TARGET):
        self.eye.transform.set_global_position(Vec3(*eye))
        self.eye.transform.set_local_rotation(Quat.look_rotation(Vec3(*target) - Vec3(*eye), Vec3(0, 0, 1)))

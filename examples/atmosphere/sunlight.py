"""Directional single scattering, cloud thickness, shadow cascades and emission."""

import json
from math import asin, pi

import numpy as np
from termin.geombase import Quat, SrgbColor, Vec3
from termin.image import write_png_rgba8_file
from termin.lighting import ShadowSettings
from termin.render import Atmosphere, scene_render_state
from termin.render_passes import TONEMAP_NONE

from density import flat
from render import offscreen, srgb8


WIDTH, HEIGHT = 192, 128
PIXEL = 8.0 / HEIGHT
DISTANCE = 12.0
DENSITY = 0.125
COLOR = (0.82, 0.64, 0.4)
SPLIT = 8.1


class Setup:
    def __call__(self, builder):
        self.state = scene_render_state(builder.scene)
        self.state.skybox_type = "solid"
        self.state.skybox_srgb_color = SrgbColor(0, 0, 0, 1)
        self.state.ambient_intensity = 0
        self.state.shadow_settings = ShadowSettings(ShadowSettings.METHOD_HARD, 1, 0)
        if not builder.asset("mesh", "Cube").ensure_loaded():
            raise RuntimeError("Cannot load occluder")
        # This beam covers Y in [1,11]. Its shadow crosses the linear split
        # at (0.1 + 16.1) / 2 metres, while the beam itself is above the fog.
        self.bar = builder.mesh("beam", position=(-1.5, 6, 3.2), scale=(2, 10, 0.4), color=(0.6, 0.2, 0.08))
        self.sun = builder.sun(direction=(0, 0, -1), intensity=4 * pi, shadows=False)
        self.light = self.sun.get_tc_component("LightComponent")
        self.light.set_field_checked("shadows_map_resolution", 1024)
        self.light.set_field_checked("cascade_count", 2)
        self.light.set_field_checked("max_distance", 16.1)
        self.light.set_field_checked("split_lambda", 0.0)
        self.light.set_field_checked("cascade_blend", True)
        self.eye = builder.entity("camera")
        camera = builder.component(self.eye, "CameraComponent").to_python()
        camera.projection_type = "orthographic"
        camera.ortho_size = HEIGHT * PIXEL / 2
        camera.near_clip = 0.1
        camera.far_clip = 32
        return camera


def run(output):
    setup = Setup()
    metrics = {}
    rows, cols = np.indices((HEIGHT, WIDTH))
    x, z = (cols + 0.5 - WIDTH / 2) * PIXEL, (HEIGHT / 2 - rows - 0.5) * PIXEL
    band = np.abs(z) < 1.65
    left = band & (np.abs(x + 1.5) < 0.7)
    right = band & (np.abs(x - 1.5) < 0.7)

    def check(name, actual, expected, tolerance=0.0015):
        delta = np.abs(actual - expected)
        metrics[name] = float(delta.max())
        print(name, "max", metrics[name], "mean", float(delta.mean()), flush=True)
        np.testing.assert_allclose(actual, expected, rtol=0, atol=tolerance, equal_nan=False, err_msg=name)

    with offscreen(WIDTH, HEIGHT, setup) as (resources, frame):
        pipeline = resources.get_pipeline_asset("SunlitAtmosphere").pipeline
        try:
            pipeline.get_pass("ColorGrading").set_field("method", int(TONEMAP_NONE))
            node = pipeline.get_pass("Atmosphere")
            node.set_field("max_distance", DISTANCE)
            node.set_field("light_distance", 14)
            node.set_field("step_size", 0.125)
            node.set_field("light_steps", 16)
            air = Atmosphere()
            air.scattering_color = COLOR
            flat(air.lower, -2, 2, DENSITY)
            setup.state.atmosphere = air

            def render():
                image = frame(pipeline)
                if not np.isfinite(image).all():
                    raise RuntimeError("Non-finite pixel in lighting experiment")
                return image

            # Unit direct source (4pi times the isotropic phase). At each
            # height the remaining thickness to the sun is constant along Y.
            unshadowed = render()
            depth_factor = np.exp(-DENSITY * (2 - z))
            expected = ((1 - np.exp(-DENSITY * DISTANCE)) * depth_factor)[..., None] * COLOR
            check("inside", unshadowed[band, :3], expected[band])
            setup.light.set_field_checked("shadows_enabled", True)
            before = render()
            setup.bar.transform.set_global_position(Vec3(1.5, 6, 3.2))
            after = render()
            write_png_rgba8_file(output / "beam.png", srgb8(np.hstack((unshadowed, before, after))))
            check("clear_right", before[right, :3], expected[right])
            check("clear_left", after[left, :3], expected[left])
            factor = 1 - np.exp(-DENSITY) + np.exp(-11 * DENSITY) - np.exp(-DISTANCE * DENSITY)
            blocked = (depth_factor * factor)[..., None] * COLOR
            check("beam_left", before[left, :3], blocked[left], 0.006)
            check("beam_right", after[right, :3], blocked[right], 0.006)

            # Move the end of the integration through the cascade transition.
            for length in (SPLIT - 0.5, SPLIT, SPLIT + 0.5):
                node.set_field("max_distance", length)
                result = render()
                blocked = ((1 - np.exp(-DENSITY)) * depth_factor)[..., None] * COLOR
                check(f"split_{length:.1f}", result[right, :3], blocked[right], 0.006)
            node.set_field("max_distance", DISTANCE)
            setup.light.set_field_checked("shadows_enabled", False)
            check("maps_off", render()[band, :3], expected[band])

            # Reverse the light. The far side of the slab must now be darker.
            setup.sun.transform.set_local_rotation(Quat.look_rotation(Vec3(0, 0, 1), Vec3(0, 1, 0)))
            below = render()
            check("sun_below", below[band, :3], expected[::-1][band])
            setup.sun.transform.set_local_rotation(Quat.look_rotation(Vec3(0, 0, -1), Vec3(0, 1, 0)))

            # The camera starts below the slab and looks up with dz/ds=0.6.
            # At s metres inside, the two optical paths have lengths s and
            # 4-0.6s. The closed form integrates their exponential exactly.
            setup.eye.transform.set_global_position(Vec3(0, 0, -3))
            setup.eye.transform.set_local_rotation(Quat.from_axis_angle(Vec3(1, 0, 0), asin(0.6)))
            region = (x < -3) & (np.abs(z) < 1.0)
            factor = np.exp(-4 * DENSITY) * -np.expm1(-0.4 * DENSITY * 4 / 0.6) / 0.4
            check("outside", render()[region, :3], np.broadcast_to(np.array(COLOR) * factor, (region.sum(), 3)))
            setup.eye.transform.set_global_position(Vec3(0, 0, 0))
            setup.eye.transform.set_local_rotation(Quat.from_axis_angle(Vec3(1, 0, 0), 0))

            # A second slab is above every tested viewing ray. It affects
            # only the illumination of the lower layer. Smoothstep has mean
            # 1/2 on its ramp, so its vertical integral is known exactly.
            node.set_field("light_steps", 64)
            air.lower.feather = 0.35
            flat(air.upper, 2.5, 4.5, 0.13)
            air.upper.feather = 0.4
            core = np.abs(z) < 1.15
            factor = (1 - np.exp(-DENSITY * DISTANCE)) * np.exp(-DENSITY * (2 - z - 0.35))
            clear_column = factor[..., None] * COLOR

            def slab(density):
                air.upper.density = density
                setup.state.atmosphere = air
                image = render()
                predicted = clear_column * np.exp(-1.6 * density)
                check(f"overhead_{density}", image[core, :3], predicted[core])
                return image

            thin = slab(0.13)
            dense = slab(1.2)
            air.gap.center = (-1.5, 6, 3.5)
            air.gap.radii = (1.5, 11, 3.5)
            air.gap.feather = 0.15
            air.gap_layers = Atmosphere.UPPER
            setup.state.atmosphere = air
            shaft = render()
            check("opening", shaft[left & core, :3], clear_column[left & core])
            check("beside_opening", shaft[right & core, :3], dense[right & core, :3])
            for name, image in (("thin", thin), ("dense", dense), ("column", shaft)):
                metrics[f"{name}_red"] = float(image[core & left, 0].mean())
            if not metrics["dense_red"] < metrics["thin_red"] < metrics["column_red"]:
                raise RuntimeError(f"Inconsistent transmission: {metrics}")
            write_png_rgba8_file(output / "shaft.png", srgb8(np.hstack((thin, dense, shaft))))

            # Both axes of integration now have a varying density. Compare a
            # practical step count to a much finer, history-free render.
            air.lower.velocity = (0.25, -0.5)
            air.lower.offset = (3.3, 5.2)
            air.lower.noise_scale = 21
            air.lower.coverage = 0.54
            air.time_seconds = 20
            air.local_fog.center = (2.0, 6, 0.25)
            air.local_fog.radii = (2, 3, 1.7)
            air.local_density = 0.26
            setup.state.atmosphere = air
            node.set_field("step_size", 0.25)
            node.set_field("light_steps", 16)
            coarse = render()
            node.set_field("step_size", 0.0625)
            node.set_field("light_steps", 64)
            fine = render()
            delta = np.abs(coarse[band, :3] - fine[band, :3])
            metrics["refinement_mean"] = float(delta.mean())
            metrics["refinement_max"] = float(delta.max())
            print("refinement", metrics["refinement_mean"], metrics["refinement_max"], flush=True)
            if delta.mean() > 0.003 or delta.max() > 0.025:
                raise RuntimeError("The lighting estimate does not converge with a finer step")

            # No sun. The ambient term is additive and has no path to a
            # directional source, so changing the upper layer cannot dim it.
            setup.light.set_field_checked("intensity", 0.0)
            air = Atmosphere()
            air.scattering_color = COLOR
            flat(air.lower, -2, 2, DENSITY)
            flat(air.upper, 2.5, 4.5, 2.5)
            setup.state.ambient_intensity = 0.38
            setup.state.atmosphere = air
            fill = render()
            rgb = np.array(COLOR) * 0.38 * (1 - np.exp(-DENSITY * DISTANCE))
            check("ambient", fill[band, :3], np.broadcast_to(rgb, (band.sum(), 3)))
            setup.state.ambient_intensity = 0
            dark = render()
            check("no_source", dark[band, :3], np.zeros((band.sum(), 3)), 0)

            # A finite, emissive ellipsoid. There is no light, background or
            # extinction, then the same region also absorbs the emitted light.
            air.lower.density = air.upper.density = 0
            air.local_emission = (0.21, 0.054, 0.008)
            air.local_fog.center = (0, 6, 0)
            air.local_fog.radii = (1.75, 2, 1.25)
            air.local_fog.feather = 0
            setup.state.atmosphere = air
            node.set_field("step_size", 0.375)
            chord = 4 * np.sqrt(np.maximum(0, 1 - (x / 1.75) ** 2 - (z / 1.25) ** 2))
            glow = render()
            check("emission", glow[band, :3], chord[band, None] * air.local_emission)
            air.local_density = 0.4
            setup.state.atmosphere = air
            absorbed = render()
            weight = -np.expm1(-0.4 * chord) / 0.4
            check("emission_absorbed", absorbed[band, :3], weight[band, None] * air.local_emission)
            write_png_rgba8_file(output / "emission.png", srgb8(np.hstack((fill, glow, absorbed))))
            node.set_field("fog_enabled", False)
            bypass = render()
            setup.state.atmosphere = None
            node.set_field("fog_enabled", True)
            check("bypass", render(), bypass, 0)
        finally:
            pipeline.destroy()

    (output / "sunlight.json").write_text(json.dumps(metrics, indent=2) + "\n", encoding="utf-8")

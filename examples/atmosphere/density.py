"""Pixel checks for the installed atmosphere graph, in linear display RGB."""

import json
from contextlib import ExitStack
from math import asin

import numpy as np
from termin.geombase import Quat, SrgbColor, Vec3
from termin.image import write_png_rgba8_file
from termin.render import Atmosphere, scene_render_state
from termin.render_passes import TONEMAP_NONE

from render import offscreen, srgb8


WIDTH, HEIGHT = 144, 96
DISTANCE = 13.77
PIXEL = 8.0 / HEIGHT
ALBEDO = (0.25, 0.6, 1.0)
FRONT = 3.55


class Setup:
    def __call__(self, builder):
        self.state = scene_render_state(builder.scene)
        self.state.skybox_type = "solid"
        self.state.skybox_srgb_color = SrgbColor(0, 0, 0, 1)
        self.state.ambient_intensity = 0
        if not builder.asset("mesh", "Cube").ensure_loaded():
            raise RuntimeError("Cannot load occluder")
        builder.mesh("block", position=(-2, FRONT + 0.25, 0), scale=(2, 0.5, 6), color=(0, 0, 0))
        self.eye = builder.entity("camera")
        camera = builder.component(self.eye, "CameraComponent").to_python()
        camera.projection_type = "orthographic"
        camera.ortho_size = HEIGHT * PIXEL / 2
        camera.near_clip = 0.1
        camera.far_clip = 32
        return camera


def flat(layer, bottom, top, density):
    layer.bottom = bottom
    layer.top = top
    layer.density = density
    layer.feather = 0
    layer.coverage = 1


def run(output):
    setup = Setup()
    errors = {}

    def check(name, actual, expected, tolerance=0.0015):
        np.testing.assert_allclose(actual, expected, rtol=0, atol=tolerance, err_msg=name, equal_nan=False)
        errors[name] = float(np.max(np.abs(actual - expected)))

    with offscreen(WIDTH, HEIGHT, setup) as (resources, frame), ExitStack() as stack:
        def graph(name):
            pipeline = resources.get_pipeline_asset(name).pipeline
            stack.callback(pipeline.destroy)
            pipeline.get_pass("ColorGrading").set_field("method", int(TONEMAP_NONE))
            return pipeline

        sampled = graph("Atmosphere")
        analytical = graph("HomogeneousFog")
        fog = analytical.get_pass("Fog")
        volume = sampled.get_pass("Atmosphere")
        for node in (volume, fog):
            node.set_field("max_distance", DISTANCE)
        state = setup.state
        air = Atmosphere()
        air.scattering_color = ALBEDO
        fog.set_field("scattering_color", list(ALBEDO))
        fog.set_field("extinction", 0.127)
        blank = frame(sampled)
        reference = frame(analytical)
        check("no_medium", blank[..., :3], np.zeros_like(blank[..., :3]), 0)
        state.atmosphere = air
        check("empty", frame(sampled), blank, 0)
        flat(air.lower, -100, 100, 0.127)
        state.atmosphere = air
        volume.set_field("fog_enabled", False)
        check("disabled", frame(sampled), blank, 0)
        volume.set_field("fog_enabled", True)
        # Neither the sky nor the occluder is an integer number of steps away.
        for step in (2.45, 0.23):
            volume.set_field("step_size", step)
            result = frame(sampled)
            check(f"homogeneous_{step}", result, reference)
            check(f"alpha_{step}", result[..., 3], blank[..., 3], 0)

        rows, columns = np.indices((HEIGHT, WIDTH))
        x = (columns + 0.5 - WIDTH / 2) * PIXEL
        z = (HEIGHT / 2 - rows - 0.5) * PIXEL
        block = (np.abs(x + 2) < 1) & (np.abs(z) < 3)
        lengths = np.where(block, FRONT, DISTANCE)

        def radiance(tau):
            return -np.expm1(-tau[..., None]) * ALBEDO

        check("world_distances", reference[..., :3], radiance(lengths * 0.127))
        # A tilted ray crosses the whole layer in 5 m, in either direction.
        volume.set_field("step_size", 1.6)
        for side, sign in (("above", 1), ("below", -1)):
            bounds = (1, 4) if sign > 0 else (-4, -1)
            flat(air.lower, *bounds, 0.23)
            state.atmosphere = air
            setup.eye.transform.set_local_rotation(Quat.from_axis_angle(Vec3(1, 0, 0), sign * asin(0.6)))
            band = (x > 0) & (np.abs(z) < 1)
            check(side, frame(sampled)[band, :3], radiance(np.full(int(band.sum()), 5 * 0.23)))
        setup.eye.transform.set_local_rotation(Quat.from_axis_angle(Vec3(1, 0, 0), 0))

        # Parallel rays on both sides of each height boundary. Include the
        # exact smooth profile, not just the presence of two nonempty bands.
        flat(air.lower, -3.5, -0.5, 0.08)
        flat(air.upper, 0.5, 3.5, 0.14)
        air.lower.feather, air.upper.feather = 0.4, 0.8
        state.atmosphere = air

        def profile(center, feather):
            v = np.clip((1 - np.abs(z - center) / 1.5) / feather, 0, 1)
            return v * v * (3 - 2 * v)

        tau = lengths * (0.08 * profile(-2, 0.4) + 0.14 * profile(2, 0.8))
        check("grazing", frame(sampled)[..., :3], radiance(tau))

        # The occluder blocks all but the outer sides of a fog ellipsoid.
        # An independent chord length predicts the optical depth of every ray.
        air.lower.density = air.upper.density = 0
        air.local_fog.center = (-2, 7, 0)
        air.local_fog.radii = (2.5, 2, 1.5)
        air.local_fog.feather = 0
        air.local_density = 0.15
        state.atmosphere = air
        volume.set_field("step_size", 0.375)
        chord = 4 * np.sqrt(np.maximum(0, 1 - ((x + 2) / 2.5) ** 2 - (z / 1.5) ** 2))
        local = frame(sampled)
        check("occluded", local[block], blank[block], 0)
        check("local", local[..., :3], radiance(0.15 * np.where(block, 0, chord)))
        volume.set_field("step_size", 0.025)
        flat(air.lower, -6, 6, 0.031)
        flat(air.upper, -5, 5, 0.074)
        air.gap = air.local_fog
        visible = np.where(block, 0, chord)
        for mask, removed in ((0, 0), (Atmosphere.LOWER, 0.031), (Atmosphere.UPPER, 0.074),
                              (Atmosphere.LOWER | Atmosphere.UPPER, 0.105)):
            air.gap_layers = mask
            state.atmosphere = air
            check(f"overlap_gap_{mask}", frame(sampled)[..., :3],
                  radiance(0.105 * lengths + (0.15 - removed) * visible), 0.0045)

        # A dense medium should converge to the source even with early exit.
        air.local_density = air.upper.density = 0
        air.gap_layers = 0
        air.lower.density = 8
        state.atmosphere = air
        check("opaque_medium", frame(sampled)[..., :3], np.broadcast_to(ALBEDO, (HEIGHT, WIDTH, 3)))

        # Moving one layer must leave the other half of the frame unchanged.
        flat(air.lower, -4, 0, 0.18)
        flat(air.upper, 0, 4, 0.18)
        for layer in (air.lower, air.upper):
            layer.noise_scale = 32
            layer.coverage = 0.5
        volume.set_field("step_size", 0.25)
        air.lower.velocity = (0.25, -0.125)
        air.upper.velocity = (-0.0625, 0.1875)
        air.lower.offset, air.upper.offset = (3, -1), (-5, 2)
        state.atmosphere = air
        state.atmosphere_time = 20
        first = frame(sampled)
        check("paused", frame(sampled), first, 1e-6)
        state.atmosphere_time = 83
        later = frame(sampled)
        state.atmosphere_time = 20
        check("seek", frame(sampled), first, 1e-6)
        for label, half in (("lower", z < 0), ("upper", z > 0)):
            delta = float(np.mean(np.abs(later[half, :3] - first[half, :3])))
            if not np.isfinite(delta) or delta < 0.01:
                raise RuntimeError(f"No measurable motion in {label} layer: {delta}")
            errors[f"motion_{label}"] = delta

        # Advance only the lower layer via its offset. One complete period in
        # the upper layer must leave it unchanged, including fine detail.
        air.time_seconds = 20
        air.lower.offset = np.add(air.lower.offset, np.multiply(air.lower.velocity, 63)).tolist()
        air.upper.offset = (27, 2)
        state.atmosphere = air
        shifted = frame(sampled)
        check("lower_motion", shifted[z < 0], later[z < 0], 0.0015)
        check("upper_period", shifted[z > 0], first[z > 0], 0.0015)
        write_png_rgba8_file(output / "density.png", srgb8(np.hstack((reference, local, first, later))))

    print("density", {k: round(v, 7) for k, v in errors.items()}, flush=True)
    (output / "density.json").write_text(json.dumps(errors, indent=2) + "\n", encoding="utf-8")

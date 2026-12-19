"""Shared cloud transmittance in Standard surfaces and single scattering."""

import json
from contextlib import ExitStack
from math import pi

import numpy as np
from termin.geombase import Quat, SrgbColor, Vec3
from termin.image import write_png_rgba8_file
from termin.render import Atmosphere, scene_render_state
from termin.render_passes import TONEMAP_NONE

from density import flat
from render import offscreen, srgb8
from volume_reference import check_volumes


WIDTH, HEIGHT = 128, 80
PIXEL = 1 / 16
EYE_Z = 1.5
LOWER, UPPER = 0.17, 0.42
FEATHER = 0.8
RADII = (1.45, 1.45, 3.6)
ROUTE = (-1.5, -0.75, 0, 0.75, 1.5)
DOWN = Vec3(0, 0, -1)
NORTH = Vec3(0, 1, 0)


class Setup:
    def __call__(self, builder):
        self.state = scene_render_state(builder.scene)
        self.state.skybox_type = "solid"
        self.state.skybox_srgb_color = SrgbColor(0, 0, 0, 1)
        self.state.ambient_intensity = 0
        if not builder.asset("mesh", "Cube").ensure_loaded():
            raise RuntimeError("Cannot load ground")
        self.floor = builder.mesh("receiver", position=(0, 0, -0.1), scale=(40, 40, 0.2), color=(0.45,) * 3)
        mat = self.floor.get_tc_component("MeshRenderer").to_python().get_overridden_material()
        mat.set_uniform_float("u_roughness", 0.85)
        mat.set_uniform_srgb_color("u_emission_color", SrgbColor(0, 0, 1, 1))
        mat.set_uniform_float("u_emission_intensity", 0.08)
        # Separate channels make attenuation of the wrong source visible.
        builder.light("lamp", position=(-1.5, 0, 2.5), intensity=3, color=(0, 1, 0))
        self.sun = builder.sun(direction=(0, 0, -1), color=(1, 0, 0), intensity=4 * pi, shadows=False)
        self.eye = builder.entity("camera", position=(0, 0, EYE_Z), rotation=Quat.look_rotation(DOWN, NORTH))
        self.camera = builder.component(self.eye, "CameraComponent").to_python()
        self.camera.projection_type = "orthographic"
        self.camera.ortho_size = HEIGHT * PIXEL / 2
        self.camera.near_clip = 0.1
        self.camera.far_clip = 32
        self.air = Atmosphere()
        self.air.scattering_color = (1, 1, 1)
        flat(self.air.lower, 0, 2, LOWER)
        flat(self.air.upper, 2, 6, UPPER)
        self.air.gap_layers = Atmosphere.UPPER
        self.air.gap.radii = RADII
        self.air.gap.feather = FEATHER
        self.opening(0)
        return self.camera

    def opening(self, x):
        self.air.gap.center = (x, 0, 4)
        self.state.atmosphere = self.air

    def receiver(self, z):
        self.floor.transform.set_global_position(Vec3(0, 0, z - 0.1))
        self.eye.transform.set_global_position(Vec3(0, 0, z + EYE_Z))


def reference(x, y, gap_x, height=0, slope=0):
    """Extinction from the receiver to the sun, independently in float64."""
    tau = np.full_like(x, LOWER * np.clip(2 - height, 0, 2))
    if height < 6:
        start = max(height, 2)
        dz = (6 - start) / 256
        for i in range(256):
            z = start + (i + 0.5) * dz
            dx = x + slope * (z - height) - gap_x
            r = np.sqrt((dx / RADII[0]) ** 2 + (y / RADII[1]) ** 2 + ((z - 4) / RADII[2]) ** 2)
            t = np.clip((1 - r) / FEATHER, 0, 1)
            tau += dz * UPPER * (1 - t * t * (3 - 2 * t))
    return np.exp(-tau * np.hypot(1, slope))


def configure(resources, name, stack):
    graph = resources.get_pipeline_asset(name).pipeline
    stack.callback(graph.destroy)
    graph.get_pass("ColorGrading").set_field("method", int(TONEMAP_NONE))
    volume = graph.get_pass("Atmosphere")
    volume.set_field("step_size", 0.125)
    volume.set_field("light_steps", 128)
    volume.set_field("max_distance", 24)
    return graph, volume


def run(output):
    setup = Setup()
    results = {}
    row, col = np.indices((HEIGHT, WIDTH))
    x, y = (col + 0.5 - WIDTH / 2) * PIXEL, (HEIGHT / 2 - row - 0.5) * PIXEL
    roi = (np.abs(x) < 3) & (np.abs(y) < 2)
    probe = (HEIGHT // 2, WIDTH // 2)
    eye_t = np.exp(-LOWER * EYE_Z)
    with offscreen(WIDTH, HEIGHT, setup) as (resources, frame), ExitStack() as stack:
        print("GPU", frame.adapter, flush=True)
        direct, direct_air = configure(resources, "SunlitAtmosphere", stack)
        for shader in ("HomogeneousFog", "SunlitAtmosphere", "DeferredPrototype"):
            graph = resources.get_pipeline_asset(shader).pipeline
            try:
                template = graph.serialize()
                if any(spec["resource_type"] == "cloud_shadow" for spec in template["pipeline_specs"]) or any(
                    p["data"].get("cloud_shadow_res") for p in template["passes"]
                ):
                    raise RuntimeError(f"{shader} unexpectedly allocated a cloud map")
            finally:
                graph.destroy()

        def render(graph, volume, enabled):
            volume.set_field("fog_enabled", enabled)
            image = frame(graph)
            if not np.isfinite(image).all():
                raise RuntimeError("Non-finite pixel")
            return image

        unshadowed = render(direct, direct_air, False)
        columns = []
        for offset in ROUTE:
            setup.opening(offset)
            lit = render(direct, direct_air, True)
            columns.append(lit[..., 0] - eye_t * unshadowed[..., 0])

        plates = []

        def check_graph(path, name):
            graph, volume = configure(resources, name, stack)
            node = graph.get_pass("Cloud Shadows")
            node.set_field("size_m", 8)
            node.set_field("light_steps", 96)
            metrics = results[path] = {}

            def check(label, actual, expected, tolerance):
                error = np.abs(actual - expected)
                peak = float(np.max(error))
                metrics[label] = max(metrics.get(label, 0), peak)
                print(path, label, peak, "mean", float(np.mean(error)), flush=True)
                np.testing.assert_allclose(actual, expected, rtol=0, atol=tolerance, equal_nan=False, err_msg=label)

            def surface(shadows=True):
                node.set_field("shadows_enabled", shadows)
                return render(graph, volume, False)

            clear = surface(False)
            if np.min(clear[roi, 0]) < 0.05 or np.mean(clear[roi, 1]) < 0.02 or np.mean(clear[roi, 2]) < 0.05:
                raise RuntimeError(f"{path} lacks the direct sun, local lamp or emission")
            points = []
            row_images = []
            for offset, direct_column in zip(ROUTE, columns, strict=True):
                setup.opening(offset)
                floor = surface()
                full = render(graph, volume, True)
                column = full[..., 0] - floor[..., 0] * eye_t
                transmission = floor[..., 0] / clear[..., 0]
                expected = reference(x, y, offset)
                check("surface", floor[roi, 0], clear[roi, 0] * expected[roi], 0.003)
                check("column", column[roi], direct_column[roi], 0.003)
                check("lamp_emission", floor[roi, 1:3], clear[roi, 1:3], 0.0005)
                for label, image in (("spot", transmission), ("beam", column)):
                    # Locate the centre of the opening above the shaded baseline.
                    weight = np.maximum(0, image - np.median(image[roi]) - 0.002) * roi
                    center = np.sum(weight * x) / np.sum(weight)
                    check(label + "_x", center, offset, 0.025)
                points.append([float(transmission[probe]), float(column[probe])])
                if offset in (-1.5, 0, 1.5):
                    row_images.append((floor, column.copy()))
            metrics["probe"] = points
            if list(np.argmax(points, axis=0)) != [2, 2] or min(np.ptp(points, axis=0)) < 0.04:
                raise RuntimeError("Spot and column must peak together at the control point")
            plates.append(np.hstack([a for a, _ in row_images]))
            plates.append(np.hstack([np.stack((b * 6, b * 4, b * 2, np.ones_like(b)), axis=-1)
                                     for _, b in row_images]))
            check("disabled", surface(False), clear, 0)
            setup.opening(0)
            for z, label in ((-1, "below"), (4, "inside"), (7, "above")):
                setup.receiver(z)
                baseline = surface(False)
                check(label, surface()[roi, 0], baseline[roi, 0] * reference(x, y, 0, z)[roi], 0.003)
            setup.receiver(0)
            slope = 0.35
            setup.sun.transform.set_local_rotation(Quat.look_rotation(Vec3(-slope, 0, -1), NORTH))
            baseline = surface(False)
            tilted = surface()
            check("tilted", tilted[roi, 0], baseline[roi, 0] * reference(x, y, 0, slope=slope)[roi], 0.004)
            setup.eye.transform.set_local_rotation(Quat.look_rotation(DOWN, Vec3(0, -1, 0)))
            check("rotate", surface()[::-1, ::-1], tilted, 0.001)
            setup.eye.transform.set_local_rotation(Quat.look_rotation(DOWN, NORTH))
            setup.sun.transform.set_local_rotation(Quat.look_rotation(DOWN, NORTH))
            node.set_field("size_m", 4)
            boundary = surface()
            outside = (np.abs(x) >= 2) | (np.abs(y) >= 2)
            check("outside", boundary[outside], clear[outside], 0)
            node.set_field("size_m", 8)

            setup.air.upper.coverage = 0.55
            setup.air.upper.velocity = (0.75, -0.2)
            setup.air.upper.noise_scale = 13
            setup.opening(2)
            setup.state.atmosphere_time = 3.0
            start = surface()
            check("paused", surface(), start, 0)
            setup.state.atmosphere_time = 70.0
            metrics["motion"] = float(np.mean(np.abs(surface()[..., 0] - start[..., 0])))
            if metrics["motion"] < 0.01:
                raise RuntimeError("Time seek did not change surface lighting")
            setup.state.atmosphere_time = 3.0
            check("seek", surface(), start, 0)
            setup.air.upper.coverage = 1
            setup.opening(0)
            check_volumes(setup, graph, frame, x, y, check)
            setup.sun.get_tc_component("LightComponent").set_field_checked("intensity", 4 * pi)
            setup.state.ambient_intensity = 0
            setup.opening(0)

        check_graph("Forward", "CloudShadows")
        check_graph("Deferred", "CloudShadowsDeferred")
        write_png_rgba8_file(output / "shadows.png", srgb8(np.vstack(plates)))
    (output / "shadows.json").write_text(json.dumps(results, indent=2), encoding="utf-8")


def benchmark(output, samples):
    from clouds import Flight, ROUTE as flight_route
    from timings import fingerprint, measure

    flight = Flight((output / "Lighthouse.scene").resolve(), True)
    flight.pipeline = "CloudShadows"
    size = 640, 360
    with offscreen(*size, flight) as (resources, frame), ExitStack() as stack:
        results = fingerprint(frame, samples, size)
        graph, _ = configure(resources, flight.pipeline, stack)
        graph.get_pass("Atmosphere").set_field("step_size", 0.5)
        graph.get_pass("Atmosphere").set_field("max_distance", 120)
        node = graph.get_pass("Cloud Shadows")
        _, eye, target = flight_route[0]
        flight.move(eye, target)
        for resolution in (128, 256):
            node.set_field("resolution", resolution)
            for moving in (False, True):
                def advance(index, moving=moving):
                    flight.state.atmosphere_time = 20 + index / 60 if moving else 20

                label = f"{resolution}_" + ("updated" if moving else "cached")
                results[label] = measure(frame, graph, samples, advance)
                print(label, results[label]["Cloud Shadows"], flush=True)
    (output / "map-timings.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")

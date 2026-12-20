"""Lit per-sample composition against exact transport through piecewise constant media."""

from contextlib import ExitStack
import json
from math import cos, pi, sin

import numpy as np
from termin.geombase import Quat, Vec3
from termin.image import write_png_rgba8_file
from termin.render import Atmosphere

from bridge import volume
from composition import (
    AIR, DISTANCE, EXTINCTION, HEIGHT, OFFSETS, PANELS, PIXEL, ROLL, SKY, WIDTH,
    Setup, graph, linear, perspective, reference, summarize,
)
from density import flat
from render import offscreen, srgb8
from timings import fingerprint, measure


PIPELINE = "CloudShadowsDeferredMSAA4"
LOWER = (-4.5, 0.9, 0.019)
UPPER = (-0.9, 4.5, 0.026)
CLOUD = (0.17, 0.23, 0.32)
BOX = (0.31, 0.12, 0.07)
EMISSION = (0.001, 0.007, 0.003)
DENSITY = 0.069
FADE = 0.6


def lighting(builder, state):
    field = Atmosphere()
    field.scattering_color = CLOUD
    flat(field.lower, *LOWER)
    flat(field.upper, *UPPER)
    for layer in (field.lower, field.upper):
        layer.feather = 2 * FADE / (layer.top - layer.bottom)
    field.volumes = [volume((0, 6, 0), (10, 4, 2.1), (0, 0, 0), BOX, DENSITY, 0, box=True, emission=EMISSION)]
    state.atmosphere = field
    # The vertical sun contributes to the air, not to the panels facing -Y.
    builder.sun(direction=(0, 0, -1), intensity=4 * pi, shadows=False)


def coordinates(eye, u, v, size=(WIDTH, HEIGHT), start=0, stop=HEIGHT):
    w, h = size
    dx = (np.arange(w)[None, :] + u - w / 2) * (HEIGHT * PIXEL / h)
    dz = (h / 2 - np.arange(start, stop)[:, None] - v) * (HEIGHT * PIXEL / h)
    return eye[0] + cos(ROLL) * dx + sin(ROLL) * dz, eye[2] - sin(ROLL) * dx + cos(ROLL) * dz


def coefficients(z, in_slab, shadows=True):
    # All panels and camera rays fit inside the box's horizontal X extent.
    # Integrate the vertical shadow column separately from the horizontal
    # camera ray. All profile transitions coincide with atlas Z slices.
    sigma, tau = np.zeros_like(z), np.zeros_like(z)
    for lo, hi, density in (LOWER, UPPER):
        edge = np.clip(np.minimum(z - lo, hi - z) / FADE, 0, 1)
        sigma += density * edge**2 * (3 - 2 * edge)
        # Integral of smoothstep on the two rims, linear between them.
        height = np.clip(hi - z, 0, hi - lo)
        rim = FADE * edge**3 * (1 - 0.5 * edge)
        column = np.where(height < FADE, rim, height - 0.5 * FADE)
        tau += density * np.where(z < lo + FADE, hi - lo - FADE - rim, column)
    scatter = sigma[..., None] * CLOUD
    emission = 0
    if in_slab:
        inside = np.abs(z) < 2.1
        tau += DENSITY * np.clip(2.1 - z, 0, 4.2)
        sigma += DENSITY * inside
        scatter += DENSITY * inside[..., None] * BOX
        emission = inside[..., None] * EMISSION
    light = 1 + np.exp(-tau[..., None]) if shadows else 2
    return sigma[..., None], scatter * light + emission


def advance(pair, medium, length):
    s, t = pair
    sigma, source = medium
    optical_depth = sigma * length
    weight = -np.expm1(-optical_depth) / sigma
    return s + t * weight * source, t * np.exp(-optical_depth)


def direct(outside, inside, d):
    pair = advance((0, 1), outside, np.minimum(d, 2))
    pair = advance(pair, inside, np.clip(d - 2, 0, 8))
    return advance(pair, outside, np.maximum(d - 10, 0))


class Transport:
    """Compare independent integrals and a sorted sweep at all required depths."""

    def __init__(self, *, shadows=True):
        self.shadows = shadows
        self.prefix_error = 0.0
        self.fp16_error = 0.0

    def __call__(self, eye, u, v):
        _, z = coordinates(eye, u, v)
        outside, inside = coefficients(z, False, self.shadows), coefficients(z, True, self.shadows)
        targets = {p.y: (p.name, p.rgb) for p in PANELS}
        targets[DISTANCE] = ("sky", SKY)
        result = {}
        pair, previous = (0, 1), 0
        for d in sorted({2, 10, *targets}):
            pair = advance(pair, inside if 2 <= previous < 10 else outside, d - previous)
            previous = d
            if d in targets:
                name, color = targets[d]
                s, t = direct(outside, inside, d)
                self.prefix_error = max(self.prefix_error, float(np.max(np.abs(pair[0] - s))),
                                        float(np.max(np.abs(pair[1] - t))))
                result[name] = s + t * linear(color)
                stored = pair[0].astype(np.float16) + pair[1].astype(np.float16) * linear(color)
                self.fp16_error = max(self.fp16_error, float(np.max(np.abs(stored - result[name]))))
        return result


class HalfPlanes:
    """Optimistic reconstruction with one unoccluded transfer plane per known distance."""

    def __init__(self, eye):
        self.planes = {k: v[::2, ::2] for k, v in Transport()(eye, 0.5, 0.5).items()}

    def __call__(self, eye, u, v):
        row, col = np.indices((HEIGHT, WIDTH))
        y = np.clip((row + v - 0.5) * 0.5, 0, HEIGHT // 2 - 1)
        x = np.clip((col + u - 0.5) * 0.5, 0, WIDTH // 2 - 1)
        i, j = y.astype(int), x.astype(int)
        dy, dx = (y - i)[..., None], (x - j)[..., None]
        ii, jj = np.minimum(i + 1, HEIGHT // 2 - 1), np.minimum(j + 1, WIDTH // 2 - 1)
        result = {}
        for key, p in self.planes.items():
            a = (1 - dx) * p[i, j] + dx * p[i, jj]
            b = (1 - dx) * p[ii, j] + dx * p[ii, jj]
            result[key] = (1 - dy) * a + dy * b
        return result


def shared_depth_model(clear, eye, depths):
    _, z = coordinates(eye, 0.5, 0.5)
    s, t = direct(coefficients(z, False), coefficients(z, True), depths[..., None])
    return s + t * clear


def work(size, samples):
    """Count midpoint evaluations on visible fragments, ignoring helper lanes."""
    w, h = size
    base = repeated = records = mixed = glass = 0
    for start in range(0, h, 64):
        stop = min(start + 64, h)
        depths = []
        any_glass = np.zeros((stop - start, w), dtype=bool)
        for u, v in OFFSETS[samples]:
            x, z = coordinates((0, 0, 0), u, v, size, start, stop)
            depth = np.full_like(z, DISTANCE)
            for p in sorted(PANELS, key=lambda a: a.y):
                hit = (np.abs(x - p.x) < p.width / 2) & (np.abs(z - p.z) < p.height / 2) & (depth > p.y)
                if p.alpha == 1:
                    depth[hit] = p.y
                else:
                    records += int(hit.sum())
                    repeated += int(hit.sum()) * int(p.y / 0.25)
                    any_glass |= hit
            depths.append(depth)
            base += int(depth.sum() / 0.25)
        mixed += int((np.ptp(depths, axis=0) > 0).sum())
        glass += int(any_glass.sum())
    return {"opaque": base, "repeated": base + repeated, "prefix_lower_bound": base,
            "saved_fraction": repeated / (base + repeated), "transparent_records": records,
            "sparse_pair_bytes": records * 8, "one_full_plane_bytes": w * h * samples * 8,
            "mixed_pixels": mixed, "glass_pixels": glass}


def compare(setup, frame, pipeline, baseline, samples, output):
    results = {}
    transport = Transport()
    node = pipeline.get_pass("Atmosphere")
    for i in range(5):
        eye = (i * 0.027, 0, i * 0.016)
        setup.eye.transform.set_global_position(Vec3(*eye))
        clear, expected, _, opaque, masks = reference(eye, samples, transport)
        reconstructed = reference(eye, samples, HalfPlanes(eye))[1]
        half = np.max(np.abs(reconstructed - expected), axis=-1)
        results.setdefault("half_planes", []).append(half[masks["visible"]])
        node.set_field("fog_enabled", False)
        disabled = frame(pipeline)
        np.testing.assert_array_equal(disabled, frame(baseline), err_msg="disabled vs direct transparent resolve")
        node.set_field("fog_enabled", True)
        image = frame(pipeline)
        np.testing.assert_array_equal(image[..., 3], disabled[..., 3])
        actual = image[..., :3]
        delta = np.max(np.abs(actual - expected), axis=-1)
        clear_error = np.max(np.abs(disabled[..., :3] - clear), axis=-1)
        for name, mask in masks.items():
            results.setdefault(name, []).append((clear_error if name == "clear" else delta)[mask])
        wrong = np.max(np.abs(shared_depth_model(clear, eye, opaque) - expected), axis=-1)
        for name in ("near", "far", "overlap", "rod_edge_sky", "rod_edge_wall"):
            if name in masks:
                results.setdefault("shared_" + name, []).append(wrong[masks[name]])
        if i == 0:
            shadow = pipeline.get_pass("Cloud Shadows")
            shadow.set_field("size_m", 12500.0)
            broad = frame(pipeline)[..., :3]
            shadow.set_field("size_m", 80.0)
            results["broad_shadow"] = [np.max(np.abs(broad - expected), axis=-1)[masks["visible"]]]
            shadow.set_field("shadows_enabled", False)
            unshadowed = frame(pipeline)[..., :3]
            shadow.set_field("shadows_enabled", True)
            sunny = reference(eye, samples, Transport(shadows=False))[1]
            for label, rhs in (("shadow_off", sunny), ("shadow_difference", actual)):
                err = np.max(np.abs(unshadowed - rhs), axis=-1)
                results[label] = [err[masks["visible"]]]
            heat = np.clip(delta * 16, 0, 1)
            diagnostic = np.stack((heat, heat ** 2, np.zeros_like(heat)), axis=-1)
            strip = np.hstack((expected, actual, diagnostic))
            write_png_rgba8_file(output, srgb8(np.dstack((strip, np.ones(strip.shape[:2])))))
    data = {key: summarize(values) for key, values in results.items()}
    # The translated perspective camera has a foreground blocker. With no
    # cloud extinction to the sun, ambient + directional light equals two.
    original = setup.state.atmosphere
    field = Atmosphere()
    flat(field.lower, -100, 100, EXTINCTION)
    field.scattering_color = [channel * 0.5 for channel in AIR]
    setup.state.atmosphere = field
    pipeline.get_pass("Cloud Shadows").set_field("shadows_enabled", False)
    data.update(perspective(pipeline, frame, setup, pass_name="Atmosphere"))
    setup.state.atmosphere = original
    setup.camera.projection_type = "orthographic"
    setup.eye.transform.set_local_rotation(Quat.from_axis_angle(Vec3(0, 1, 0), ROLL))
    data["prefix_error"] = transport.prefix_error
    data["fp16_error"] = transport.fp16_error
    data["work"] = work((WIDTH, HEIGHT), samples)
    return data


def run(output, samples=0):
    size = (1920, 1080) if samples else (WIDTH, HEIGHT)
    setup = Setup((output / "LitPanels.scene").resolve(), pipeline=PIPELINE, lighting=lighting)
    results = {}
    with offscreen(*size, setup) as (resources, frame), ExitStack() as stack:
        print("GPU", frame.adapter, flush=True)
        if samples:
            results["benchmark"] = fingerprint(frame, samples, size)
        for n in (1, 4):
            name = f"Deferred{n}"
            pipeline = graph(resources, "Deferred", n, lit=True)
            stack.callback(pipeline.destroy)
            baseline = graph(resources, "Deferred", n, lit=True, bypass=True)
            stack.callback(baseline.destroy)
            if samples:
                data = {"work": work(size, n)}
                # Optimistic bound only: no transparent integration, no prefix
                # gather, no storage. Its colours are deliberately not used.
                optimistic = graph(resources, "Deferred", n, lit=True, opaque_only=True)
                stack.callback(optimistic.destroy)
                for label, draw in (("bypass", baseline), ("disabled", pipeline), ("opaque_only", optimistic),
                                    ("lit", pipeline)):
                    pipeline.get_pass("Atmosphere").set_field("fog_enabled", label == "lit")
                    data[label] = measure(frame, draw, samples, lambda i: None)
            else:
                data = compare(setup, frame, pipeline, baseline, n, output / f"{name}.png")
            results[name] = data
            print(name, json.dumps(data), flush=True)
    name = "lit-timing" if samples else "lit"
    (output / (name + ".json")).write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")

"""Reproducible Vulkan cost and quality comparison on the saved lighthouse scene."""

import json
from contextlib import ExitStack

import numpy as np
from termin.image import write_png_rgba8_file
from termin.render_framework import RenderPipeline

from clouds import Flight, ROUTE
from render import offscreen, srgb8
from timings import fingerprint, measure


SIZE = (1920, 1080)
VIEWS = ("overview", "inside", "rail")
MODES = (
    "off", "copy", "density", "reference", "skip", "half", "refine",
    "single", "single_refine", "mapped", "mapped_refine", "mapped_single", "mapped_single_refine",
)
CANDIDATES = ("half", "refine", "single", "single_refine", "mapped_refine", "mapped_single", "mapped_single_refine")


def pose(flight, view, fraction=0.5):
    if view == "rail":
        # Move parallel to a row of 7 cm posts, with distant geometry behind them.
        x = -12 + fraction * 6
        flight.move((x, 6, 8.6), (x + 1.4, 18, 8.1))
    else:
        _, eye, target = ROUTE[0 if view == "overview" else 1]
        flight.move(eye, target)


def no_atmosphere(resources, template):
    """No medium, auxiliary depth target, coverage tile or transfer pass."""
    data = template.serialize()
    data["name"] = "LighthouseWithoutAtmosphere"
    data["passes"] = [p for p in data["passes"] if p["type"] not in ("DepthPass", "SunlitAtmospherePass")]
    color = next(p for p in data["passes"] if p["type"] == "ColorPass")
    tone = next(p for p in data["passes"] if p["type"] == "ColorGradingPass")
    tone["data"]["input_res"] = color["data"]["output_res"]
    data["pipeline_specs"] = [s for s in data["pipeline_specs"] if s["resource"] not in ("linear_depth", "fog_hdr")]
    return RenderPipeline.deserialize(data, resources)


class Graphs:
    def __init__(self, resources, stack):
        def load(name):
            graph = resources.get_pipeline_asset(name).pipeline
            stack.callback(graph.destroy)
            return graph

        self.reference = load("SunlitAtmosphere")
        self.unlit = load("Atmosphere")
        self.mapped = load("CloudShadows")
        self.off = no_atmosphere(resources, self.reference)
        stack.callback(self.off.destroy)

    def set_mode(self, mode):
        if mode == "off":
            return self.off
        if mode == "density":
            return self.unlit
        graph = self.mapped if mode.startswith("mapped") else self.reference
        node = graph.get_pass("Atmosphere")
        node.set_field("fog_enabled", mode != "copy")
        node.set_field("half_resolution", mode == "half" or mode.endswith("refine"))
        node.set_field("refine_edges", mode != "half")
        node.set_field("skip_empty", mode == "skip")
        node.set_field("single_shadow_sample", "single" in mode)
        return graph


def edge_metrics(image, reference):
    # Adjacent-pixel contrast in linear display RGB. Include both sides of
    # every reference silhouette with an absolute channel step above 0.1.
    error = np.abs(image[..., :3] - reference[..., :3])
    mask = np.zeros(error.shape[:2], dtype=bool)
    total, contrast = 0.0, 0.0
    for axis in (0, 1):
        gradient = np.max(np.abs(np.diff(reference[..., :3], axis=axis)), axis=2)
        candidate = np.max(np.abs(np.diff(image[..., :3], axis=axis)), axis=2)
        selected = gradient > 0.1
        total += float(gradient[selected].sum())
        contrast += float(candidate[selected].sum())
        mask.swapaxes(0, axis)[:-1] |= selected.swapaxes(0, axis)
        mask.swapaxes(0, axis)[1:] |= selected.swapaxes(0, axis)
    if not mask.any():
        raise RuntimeError("No reference edges in this view")
    return {"mean": float(error.mean()), "max": float(error.max()), "p99": float(np.percentile(error, 99)),
            "edge_pixels": int(mask.sum()), "edge_mean": float(error[mask].mean()),
            "edge_max": float(error[mask].max()), "contrast_ratio": contrast / total}


def temporal_error(flight, frame, graphs):
    # Compare changes *relative to the full-resolution animation*. This
    # removes motion of the reference itself, including its own aliasing.
    previous = {}
    deltas = {key: [] for key in ("half", "refine", "single_refine", "mapped_single_refine")}
    for i in range(12):
        # Around a quarter of a pixel per frame at the closest rail.
        pose(flight, "rail", 0.5 + (i - 5.5) * 0.0003)
        direct = frame(graphs.set_mode("reference"))
        mapped = frame(graphs.set_mode("mapped"))
        for mode, series in deltas.items():
            reference = mapped if mode.startswith("mapped") else direct
            error = frame(graphs.set_mode(mode))[..., :3] - reference[..., :3]
            if mode in previous:
                change = np.abs(error - previous[mode])
                series.append([float(np.mean(change)), float(np.max(change))])
            previous[mode] = error
    return {mode: {"mean": float(np.mean(np.array(series)[:, 0])), "max": float(np.max(np.array(series)[:, 1]))}
            for mode, series in deltas.items()}


def comparison_strip(images):
    """Mean colour and peak absolute error for each 4x4 display block."""
    full, fast = images["mapped"], images["mapped_single_refine"]

    def blocks(image):
        return image.reshape(SIZE[1] // 4, 4, SIZE[0] // 4, 4, 4)

    residual = blocks(np.abs(full - fast)).max(axis=(1, 3)) * 16
    residual[..., 3] = 1
    return srgb8(np.hstack((blocks(full).mean(axis=(1, 3)), blocks(fast).mean(axis=(1, 3)), residual)))


def capture_quality(output, view, flight, frame, graphs):
    pose(flight, view)
    images = {}
    for mode in MODES:
        if mode == "density":
            continue
        image = frame(graphs.set_mode(mode))
        if not np.isfinite(image).all():
            raise RuntimeError(f"Bad pixels in {view}/{mode}")
        images[mode] = image
        if mode not in ("copy", "skip"):
            write_png_rgba8_file(output / f"{view}-{mode}.png", srgb8(image))
    np.testing.assert_array_equal(images["off"], images["copy"])
    np.testing.assert_array_equal(images["skip"], images["reference"])
    metrics = {}
    for mode in CANDIDATES:
        reference = images["mapped" if mode.startswith("mapped") else "reference"]
        metrics[mode] = edge_metrics(images[mode], reference)
        np.testing.assert_array_equal(images[mode][..., 3], reference[..., 3])
        if mode == "refine":
            # Make the residual visible without resampling the comparison.
            residual = np.abs(images[mode] - reference)
            residual[..., 3] = 1
            write_png_rgba8_file(output / f"{view}-error-x16.png", srgb8(residual * 16))

    # Change the camera discontinuously, move the weather, then return to
    # this exact frame with no intervening convergence frames.
    for mode in ("refine", "single_refine", "mapped_single_refine"):
        graph = graphs.set_mode(mode)
        pose(flight, "overview" if view == "inside" else "inside")
        flight.state.atmosphere_time = 83
        frame(graph, readback=False)
        pose(flight, view)
        flight.state.atmosphere_time = 20
        back = frame(graph)
        metrics[mode]["seek"] = float(np.max(np.abs(back - images[mode])))
        np.testing.assert_array_equal(back, images[mode])
    return metrics, comparison_strip(images)


def run(output, samples):
    flight = Flight((output / "Lighthouse.scene").resolve(), True)
    with offscreen(*SIZE, flight) as (resources, frame), ExitStack() as stack:
        results = fingerprint(frame, samples, SIZE)
        graphs = Graphs(resources, stack)
        results["weather_time"] = 20
        results["rail_distance_m"] = 6
        results["moving_weather_interval_s"] = 1 / 60
        print(results, flush=True)
        strips = []
        for view in VIEWS:
            view_data = results[view] = {}
            view_data["quality"], strip = capture_quality(output, view, flight, frame, graphs)
            strips.append(strip)
            print(view, "quality", view_data["quality"], flush=True)
            for mode in (*MODES, "moving"):
                graph = graphs.set_mode("mapped_single_refine" if mode == "moving" else mode)

                def advance(index, view=view, mode=mode):
                    # Same pose sequence and wind time for each measurement.
                    if mode == "moving":
                        flight.state.atmosphere_time = 20 + index * results["moving_weather_interval_s"]
                    if view == "rail":
                        pose(flight, view, max(index, 0) / max(samples - 1, 1))

                pose(flight, view)
                data = measure(frame, graph, samples, advance)
                view_data[mode] = data
                flight.state.atmosphere_time = 20
                print(view, mode, "sum", data["sum"], "atmosphere", data.get("Atmosphere"), flush=True)
            (output / "performance.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
        write_png_rgba8_file(output / "comparison.png", np.vstack(strips))
        results["temporal"] = temporal_error(flight, frame, graphs)
        print("temporal", results["temporal"], flush=True)
        (output / "performance.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")

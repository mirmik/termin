"""Compare interval integration, independent media and their shared cloud shadows."""

import json
from contextlib import ExitStack

import numpy as np
from termin.image import write_png_rgba8_file
from termin.render_passes import TONEMAP_NONE

from bridge import Crossing, PARTS, weather
from render import offscreen, srgb8
from timings import fingerprint, measure


# Distance, base step, minimum local step. A positive minimum equal to the
# base step isolates the effect of clipping at boundaries without refinement.
MODES = {
    "reference": (900, 0.25, 0),
    "uniform_8": (900, 8, 0),
    "uniform_1_5": (900, 1.5, 0),
    "boundaries": (900, 8, 8),
    "detail": (900, 8, 0.25),
    "uniform_6km": (6000, 8, 0),
    "detail_6km": (6000, 8, 0.25),
    "half_6km": (6000, 8, 0.25),
}


def errors(image, reference):
    delta = np.max(np.abs(image[..., :3] - reference[..., :3]), axis=-1)
    return {"mean": float(delta.mean()), "max": float(delta.max()), "p99": float(np.percentile(delta, 99)),
            "above_005": float((delta > 0.05).mean())}


def configure(graph, mode):
    distance, base, fine = MODES[mode]
    air = graph.get_pass("Atmosphere")
    for key, value in dict(max_distance=float(distance), step_size=float(base), local_step_size=float(fine),
                           skip_empty=True, single_shadow_sample=True, half_resolution=mode == "half_6km",
                           refine_edges=True).items():
        air.set_field(key, value)


def count_steps(frame, graph):
    """Read the actual number of camera samples, including early exits."""
    tone = graph.get_pass("ColorGrading")
    air = graph.get_pass("Atmosphere")
    method = tone.get_field("method")
    exposure_ev = tone.get_field("exposure_ev")
    tone.set_field("method", int(TONEMAP_NONE))
    tone.set_field("exposure_ev", 0.0)
    air.set_field("show_sample_count", True)
    try:
        diagnostic = frame(graph)
    finally:
        air.set_field("show_sample_count", False)
        tone.set_field("method", method)
        tone.set_field("exposure_ev", exposure_ev)
    count = np.rint(255 * diagnostic[..., 0]) + 256 * np.rint(255 * diagnostic[..., 1])
    return {"mean": float(count.mean()), "max": int(count.max()), "sum": int(count.sum(dtype=np.float64)),
            "p95": float(np.percentile(count, 95)), "empty": int((count == 0).sum())}


def save(output, name, image):
    if not np.isfinite(image).all():
        raise RuntimeError(f"Non-finite pixel in {name}")
    write_png_rgba8_file(str(output / (name + ".png")), srgb8(image))


def preview(image):
    """Average linear pixels before encoding the comparison plates."""
    h, w, channels = image.shape
    scale = max(w // 640, 1)
    return image.reshape(h // scale, scale, w // scale, scale, channels).mean(axis=(1, 3))


def trajectory(output, scene, graph, frame):
    # At (x,y)=(0,-13) the actual top of the ribbon is 14.479 m.
    # A constant view direction isolates movement across the boundary.
    results, previous, rows = [], {}, []
    for i, z in enumerate(np.linspace(15.05, 13.45, 9)):
        scene.move((0, -13, z), (0, 20, z + 1.6))
        row = {"z": float(z)}
        configure(graph, "reference")
        reference = frame(graph)
        plates = []
        if i in (0, 4, 8):
            save(output, f"edge-{i}-reference", reference)
        for key in ("uniform_8", "detail"):
            configure(graph, key)
            candidate = frame(graph)
            if i in (0, 4, 8):
                save(output, f"edge-{i}-{key}", candidate)
                plates.append(preview(candidate))
            row[key] = errors(candidate, reference)
            residual = candidate[..., :3] - reference[..., :3]
            if key in previous:
                row[key]["change"] = float(np.abs(residual - previous[key]).mean())
            previous[key] = residual
        results.append(row)
        if plates:
            rows.append(np.hstack(plates))
    scene.move()
    save(output, "crossing", np.vstack(rows))
    return results


def benchmark(scene, graph, frame, samples):
    timings = {}

    def tick(i):
        scene.state.atmosphere_time = 20 + i / 60

    for key in ("uniform_6km", "detail_6km", "half_6km", "ellipsoid", "layers_only", "stationary"):
        scene.state.atmosphere = weather(PARTS[2:] if key == "layers_only" else (), box=key != "ellipsoid")
        configure(graph, key if key in MODES else "detail_6km")
        result = measure(frame, graph, samples, tick if key != "stationary" else lambda i: None)
        timings[key] = {label: ms for label, ms in result.items()
                        if label.startswith("Atmosphere") or label in ("sum", "Cloud Shadows")}
    return timings


def run(output, samples=0):
    size = (1920, 1080) if samples else (320, 180)
    scene = Crossing()
    with offscreen(*size, scene) as (resources, frame), ExitStack() as stack:
        print("GPU", frame.adapter, flush=True)
        graph = resources.get_pipeline_asset("CloudShadowsDeferred").pipeline
        stack.callback(graph.destroy)
        shadow = graph.get_pass("Cloud Shadows")
        for key, value in dict(resolution=256, size_m=12500.0, light_steps=64).items():
            shadow.set_field(key, value)
        data = {"size": size, "error_900m": {}, "counts": {}, "parts": {}}
        # Compare steady draws. Initial material preparation can change
        # draw order at depth ties between intersecting beams.
        configure(graph, "reference")
        initial = frame(graph)
        comparison = []
        for key in MODES:
            configure(graph, key)
            image = frame(graph)
            save(output, key, image)
            if key != "half_6km":
                data["counts"][key] = count_steps(frame, graph)
            if key in ("reference", "uniform_8", "detail"):
                comparison.append(preview(image))
            if key == "reference":
                reference = image
                data["first_vs_warm"] = errors(initial, reference)
                data["repeat"] = errors(frame(graph), reference)
            elif MODES[key][0] == 900:
                data["error_900m"][key] = errors(image, reference)
                if key == "detail":
                    near = image
            elif key == "detail_6km":
                whole = image
                data["beyond_900m"] = errors(whole, near)
            elif key == "half_6km":
                data["half_vs_full"] = errors(image, whole)
            print(key, data["counts"].get(key), data["error_900m"].get(key), flush=True)

        configure(graph, "detail_6km")
        save(output, "steps", np.hstack(comparison))
        scene.state.atmosphere_time = 83
        changed = frame(graph)
        save(output, "t83", changed)
        data["motion"] = errors(changed, whole)
        scene.state.atmosphere_time = 20
        data["seek"] = errors(frame(graph), whole)
        variants = [preview(whole)]
        for name in (*PARTS, "ellipsoid"):
            scene.state.atmosphere = weather([name], box=name != "ellipsoid")
            image = frame(graph)
            save(output, "without-" + name if name != "ellipsoid" else name, image)
            data["parts"][name] = errors(image, whole)
            if name in PARTS:
                variants.append(preview(image))
            else:
                save(output, "shapes", np.hstack((variants[0], preview(image))))
        save(output, "components", np.vstack((np.hstack(variants[:3]), np.hstack(variants[3:]))))
        scene.state.atmosphere = weather()
        data["edge"] = trajectory(output, scene, graph, frame)
        if samples:
            data["benchmark"] = fingerprint(frame, samples, size)
            data["timings"] = benchmark(scene, graph, frame, samples)

    (output / "volumes.json").write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
    print("seek", data["seek"], "motion", data["motion"], flush=True)

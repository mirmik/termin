"""Browser checks for retained charts, their controls and standalone examples."""

import math
import time
from collections import Counter
from pathlib import Path

from .devtools import DevToolsSocket, chart_screenshot, console_diagnostics, decode_png, evaluate, offline_page


def chart_frame(devtools: DevToolsSocket) -> dict:
    # The central half of the canvas contains both the plotted series and the X-axis caption.
    bounds, png = chart_screenshot(devtools, width_fraction=0.5)
    width, height, channels, rows = decode_png(png)
    series_rows = []
    series_colors = Counter()
    plot_colors = Counter()
    caption_pixels = 0
    for y, row in enumerate(rows):
        if height // 10 < y < height * 9 // 10:
            if y % 7 == 0:
                plot_colors.update(tuple(row[i:i + 3]) for i in range(0, len(row), channels * 7))
            # The native line is teal; axes, grids, and label glyphs are gray.
            teal = sum(1 for i in range(0, len(row), channels)
                       if row[i + 1] > 120 and row[i + 1] > row[i] + 45 and row[i + 2] > row[i] + 35)
            if teal >= width * 0.75:
                series_rows.append(y)
                series_colors.update(tuple(row[i:i + 3]) for i in range(0, len(row), channels))
        if height - 26 <= y < height - 5:
            caption_pixels += sum(1 for i in range(0, len(row), channels)
                                  if min(row[i:i + 3]) > 130)
    if not series_rows or caption_pixels < 12:
        raise RuntimeError(f"RetainedChart2D native pixel probes failed: "
                           f"{bounds=}, {series_rows=}, {caption_pixels=}; console={console_diagnostics(devtools)}")
    color = series_colors.most_common(1)[0][0]
    background = plot_colors.most_common(1)[0][0]
    for feature, sampled, expected in (
        ("line", color, (15, 209, 168)), ("plot background", background, (31, 33, 41)),
    ):
        if max(abs(a - b) for a, b in zip(sampled, expected, strict=True)) > 3:
            raise RuntimeError(f"RetainedChart2D {feature} sRGB mismatch: expected {expected}, got {sampled}")
    return {"bounds": bounds, "line_y": sum(series_rows) / len(series_rows),
            "line_rgb": color, "plot_rgb": background, "caption_pixels": caption_pixels}


def open_chart(devtools: DevToolsSocket, url: str, backend: str | None, name: str) -> str:
    chart_url = f"{url}?backend={backend}" if backend else url
    devtools.call("Page.navigate", {"url": chart_url})
    state = None
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline:
        state = evaluate(devtools, f"""(() => {{
            const page = globalThis.__termin{name};
            return page && {{url:location.href, status:page.status, backend:page.backend, error:page.error}};
        }})()""")
        if state and state["url"] == chart_url and state["status"] in ("ready", "error"):
            break
        time.sleep(0.05)
    expected = (backend,) if backend else ("webgpu", "webgl2")
    if not state or state["url"] != chart_url or state["status"] != "ready" or state["backend"] not in expected:
        raise RuntimeError(f"Retained{name} failed to initialize on {backend}: {state}; "
                           f"console={console_diagnostics(devtools)}")
    return f"globalThis.__termin{name}.chart"


def scientific_script(devtools: DevToolsSocket, chart: str, body: str):
    return evaluate(devtools, """(() => {
        const c = """ + chart + """, p = globalThis.__chartProbes ??= {}, red = [1, 0, 0];
        const reject = operation => {
            try { operation(); }
            catch (error) { if (error instanceof Error && error.message) return; throw error; }
            throw Error("Invalid chart operation succeeded: " + operation);
        };
        """ + body + "})()")


def check_chart_controls(devtools: DevToolsSocket, chart: str, *, surface: bool = False) -> list[str]:
    # Exercise the shipped examples in addition to invoking the library directly.
    modes = ["mesh", "waterfall", "surface"] if surface else [
        "polar", "histogram", "stem", "errorbar", "profiles", "contour", "line",
    ]
    for mode in modes:
        scientific_script(devtools, chart, f"""
            const select = document.querySelector("#display-mode");
            const failures = [];
            const onError = event => failures.push(event.message);
            window.addEventListener("error", onError);
            try {{
                select.value = "{mode}";
                if (!select.value || select.disabled) throw Error("Missing chart control for {mode}");
                select.dispatchEvent(new Event("change"));
                document.querySelector("#change-series, #change-surface").click();
                document.querySelector("#reset-range, #reset-camera").click();
                if (select.value === "mesh") c.setMeshStyle({{hiddenLines: false}});
                if (select.value === "waterfall") c.setWaterfallStyle({{filled: false}});
            }} finally {{
                window.removeEventListener("error", onError);
            }}
            if (failures.length) throw Error("Example {mode} failed " + failures.join(", "));
        """)
    return modes


def chart_color_pixels(devtools: DevToolsSocket, channel: int = 0) -> set[tuple[int, int]]:
    # Explicit, saturated series colors isolate geometry from labels and the native grid.
    _, png = chart_screenshot(devtools)
    _, _, channels, rows = decode_png(png)
    return {(i // channels, y) for y, row in enumerate(rows) for i in range(0, len(row), channels)
            if row[i + channel] > 135 and row[i + (channel + 1) % 3] < 90 and row[i + (channel + 2) % 3] < 90}


def pixel_bands(positions, gap: int = 2) -> list[tuple[int, int]]:
    bands = []
    for pos in sorted(set(positions)):
        if not bands or pos > bands[-1][1] + gap:
            bands.append((pos, pos))
        else:
            bands[-1] = (bands[-1][0], pos)
    return bands


def check_scientific_chart(devtools: DevToolsSocket, chart: str) -> dict:
    def run(body):
        return scientific_script(devtools, chart, body)

    def dimensions():
        points = chart_color_pixels(devtools)
        if len(points) < 200:
            raise RuntimeError(f"Polar line missing: {len(points)} colored pixels")
        x, y = zip(*points, strict=True)
        return max(x) - min(x), max(y) - min(y)

    run("""
        c.setData([], []);
        Object.assign(c.canvas.style, {width: "620px", height: "280px"});
        c.resize();
        c.setPolarAxes({radialMin: 0, radialMax: 1, clockwise: true, labelUnits: "degrees", angularTicks: 8});
        p.angles = Array.from({length: 72}, (_, i) => i * 5);
        p.series = c.addPolar(p.angles, p.angles.map(() => .5), {
            units: "degrees", style: {color: red, closed: true, width: 3, markerSize: 0}
        });
    """)
    small = dimensions()
    axes = run("""
        p.series.setData(Float64Array.from(p.angles, a => a * Math.PI / 180), p.angles.map(() => .8));
        reject(() => c.addStem([1], [1]));
        reject(() => p.series.setData([0, 1], [1]));
        c.setPolarAxes({zeroAngleRad: Math.PI / 2, labelUnits: "radians"});
        return c.getPolarAxes();
    """)
    large = dimensions()
    if (abs(large[0] - large[1]) > 3 or large[0] < small[0] * 1.45 or axes["labelUnits"] != "radians"
            or not axes["clockwise"] or axes["angularTicks"] != 8 or not math.isclose(axes["zeroAngleRad"], math.pi / 2)):
        raise RuntimeError(f"Polar scale or aspect ratio changed on wide canvas: {small=}, {large=}, {axes=}")

    bins = run("""
        p.removed = p.series;
        p.removed.remove();
        c.setRange({xMin: 0, xMax: 4, yMin: 0, yMax: 4});
        p.series = c.addHistogram([.3, 1.3, 1.5, 2.4, 3.8, 4], {bins: 4, range: [0, 4], style: {fill: red, width: 0}});
        if (p.series.getBins().map(b => b.count).join() !== "1,2,1,2") throw Error("Incorrect native bin counts");
        p.series.setData([], {edges: [0, 1, 2, 3, 4], counts: [1, 3, 2, 4]});
        reject(() => p.removed.remove());
        reject(() => p.series.setData([1], {edges: [0, 2, 1]}));
        reject(() => p.series.setData([], {edges: [0, 1], counts: [-1]}));
        reject(() => p.series.setData([], {bins: 2 ** 32}));
        return p.series.getBins();
    """)
    points = chart_color_pixels(devtools)
    if [b["height"] for b in bins] != [1, 3, 2, 4] or len(points) < 3000:
        raise RuntimeError(f"Unexpected retained histogram: {bins=}, pixels={len(points)}")
    columns = Counter(x for x, _ in points)
    left, right = min(columns), max(columns)
    width = right - left + 1
    top, bottom = min(y for _, y in points), max(y for _, y in points)
    height = bottom - top + 1
    heights = [columns[round(left + (i + .5) * width / 4)] for i in range(4)]
    if any(abs(h - b["height"] * height / 4) > 2 for h, b in zip(heights, bins, strict=True)):
        raise RuntimeError(f"Histogram columns disagree with native bins: {heights=}, {height=}, {bins=}")
    hit = run(f"return p.series.nearest({left + width * .375}, {bottom - height * .25})")
    if not hit or (hit["index"], hit["xMin"], hit["xMax"], hit["y"], hit["count"]) != (1, 1, 2, 3, 3):
        raise RuntimeError(f"Histogram pixel query returned the wrong bin: {hit=}")
    run(f"""
        const n = 2n ** 64n - 1n;
        p.series.setData([], {{edges: [0, 4], counts: [n], normalization: "probability"}});
        reject(() => p.series.setData([], {{edges: [0, 1, 4], counts: [n, 1]}}));
        if (p.series.getBins()[0].count !== n ||
            p.series.nearest({left + width / 2}, {bottom - height / 8})?.count !== n)
            throw Error("Histogram lost precision for an unsigned 64-bit count");
    """)

    def check_bands(kind: str, positions: list, start: int, length: int, expected: tuple[int, ...]):
        bands = pixel_bands(positions)
        if len(bands) != len(expected) or any(
                abs((lo + hi) / 2 - (start + length * value / 4)) > 3
                for (lo, hi), value in zip(bands, expected, strict=True)):
            raise RuntimeError(f"Unexpected {kind} positions: {bands=}, {start=}, {length=}, {expected=}")
        return bands

    run("""
        p.series.remove();
        p.series = c.addStem([1, 3], [1, 1], {style: {color: red, width: 3, markerSize: 0, baselineWidth: 0}});
        p.series.setData([1, 3], [3, 2]);
        reject(() => p.series.setData([1, 2], [1]));
    """)
    stems = chart_color_pixels(devtools)
    stem_bands = check_bands("stem", [x for x, _ in stems], left, width, (1, 3))
    for (lo, hi), value in zip(stem_bands, (3, 2), strict=True):
        rows = {y for x, y in stems if lo <= x <= hi}
        if hi - lo > 4 or abs(len(rows) - height * value / 4) > 2 or abs(max(rows) - bottom) > 1:
            raise RuntimeError(f"Incorrect stem endpoints: {stem_bands=}, {len(rows)=}, {value=}")

    run("""
        p.series.remove();
        p.series = c.addErrorbar([1, 3], [1, 1], {yError: .25, style: {color: red, width: 3, markerSize: 0}});
        p.series.setData([1, 3], [2, 2], {xError: .25, yError: {minus: [1, 1.5], plus: .5}});
        p.series.setStyle({lineWidth: 0, capSize: 10});
        reject(() => p.series.setData([1, 3], [2, 2], {yError: -.5}));
    """)
    errors = chart_color_pixels(devtools)
    error_bands = check_bands("errorbar", [x for x, _ in errors], left, width, (1, 3))
    for (lo, hi), extent in zip(error_bands, (1.5, 2), strict=True):
        rows = {y for x, y in errors if lo <= x <= hi}
        if abs(hi - lo - width / 8) > 4 or abs(len(rows) - height * extent / 4) > 4:
            raise RuntimeError(f"Missing horizontal or vertical error: {error_bands=}, {len(rows)=}, {extent=}")

    run("""
        p.series.remove();
        p.axis = [0, 2, 4];
        const z = [0, 0, 0, 2, 2, 2, 4, 4, 4];
        p.series = c.addCrossSections(p.axis, p.axis, z, {step: 2, style: {width: 3}});
        p.series.setData(p.axis, p.axis, z, {axis: "x", coordinates: [1, 3]});
        reject(() => p.series.setData(p.axis, p.axis, z, {indices: [3]}));
        if (p.series.getProfileCount() !== 2) throw Error("Incorrect profile count");
        for (const i of [0, 1]) {
            const profile = p.series.getProfile(i);
            if (profile.coordinate !== i * 2 + 1 || profile.x.join() !== "0,2,4" ||
                !profile.y.every(v => v === profile.coordinate)) throw Error("Invalid profile interpolation");
            p.series.setProfileStyle(i, {color: red, name: "Профиль " + i});
        }
    """)
    profiles = chart_color_pixels(devtools)
    profile_bands = check_bands("cross-section", [y for _, y in profiles], top, height, (1, 3))
    run("""
        p.series.setData([2], [0, 1, 2, 3, 4], [1, 1, NaN, 1, 1], {axis: "y", indices: [0]});
        p.series.setProfileStyle(0, {color: red});
        const profile = p.series.getProfile(0);
        if (profile.coordinate !== 2 || profile.x.join() !== "0,1,2,3,4" ||
            profile.y.join() !== "1,1,NaN,1,1") throw Error("Profile along Y lost a missing sample");
        reject(() => p.series.getProfile(1));
    """)
    segments = pixel_bands(x for x, _ in chart_color_pixels(devtools))
    if len(segments) != 2 or abs(segments[1][0] - segments[0][1] - width / 2) > 4:
        raise RuntimeError(f"Missing sample did not split the profile at X=2: {segments=}")
    run("""
        p.series.remove();
        const z = [0, 2, 4, 0, 2, 4, 0, 2, 4];
        p.series = c.addContour(p.axis, p.axis, z, {levels: [1, 3], style: {width: 3, color: red, labels: false}});
        p.series.setData(p.axis, p.axis, new Float64Array(9));
        if (p.series.getLevels().length) throw Error("Constant grid produced automatic contour levels");
        p.series.setData(p.axis, p.axis, z, {levels: 3});
        reject(() => p.series.setData(p.axis, p.axis, z.slice(1)));
        reject(() => p.series.setData([0, 2, 1], p.axis, z));
        if (p.series.getLevels().join() !== "1,2,3") throw Error("Invalid automatic contour levels");
    """)
    contours = chart_color_pixels(devtools)
    contour_bands = check_bands("contour", [x for x, _ in contours], left, width, (1, 2, 3))
    run("""
        const before = c.getRange();
        c.canvas.dispatchEvent(new KeyboardEvent("keydown", {key: "+"}));
        const after = c.getRange();
        if (!(after.xMax - after.xMin < before.xMax - before.xMin)) throw Error("Scientific zoom failed");
        p.series.setVisible(false);
    """)
    if chart_color_pixels(devtools):
        raise RuntimeError("Hiding the contour left stale geometry")
    return {"polar": [small, large], "histogram_heights": heights, "stems": stem_bands, "errors": error_bands,
            "profiles": profile_bands, "contours": contour_bands}


def check_chart(devtools: DevToolsSocket, url: str, backend: str) -> dict:
    chart = open_chart(devtools, url, backend, "Chart2D")
    initial = evaluate(devtools, f"{chart}.getRange()")
    x_min, x_max = initial["xMin"], initial["xMax"]
    y_span = initial["yMax"] - initial["yMin"]
    if not (x_max > x_min and y_span > 0):
        raise RuntimeError(f"Invalid initial chart range: {initial}")

    frames = []
    for fraction in (0.75, 0.25):
        y = initial["yMin"] + fraction * y_span
        evaluate(devtools, f"{chart}.setData(new Float64Array([{x_min},{x_max}]), [{y},{y}]); true")
        frames.append(chart_frame(devtools))
    bounds = frames[1]["bounds"]
    if frames[1]["line_y"] - frames[0]["line_y"] < bounds["height"] * 0.25:
        raise RuntimeError(f"Replacing the chart series didn't move it down the plot: {frames}")

    x, y = bounds["x"] + bounds["width"] * 0.55, bounds["y"] + bounds["height"] * 0.45
    devtools.call("Input.dispatchMouseEvent", {
        "type": "mouseWheel", "x": x, "y": y, "deltaX": 0, "deltaY": -100,
    })
    zoomed = chart_frame(devtools)
    zoom_range = evaluate(devtools, f"{chart}.getRange()")
    zoom_span = zoom_range["xMax"] - zoom_range["xMin"]
    if not (0 < zoom_span < x_max - x_min) or abs(zoomed["line_y"] - frames[1]["line_y"]) < 2:
        raise RuntimeError(f"Wheel zoom failed: {initial=}, {zoom_range=}, {zoomed=}")

    for action, dx, dy, buttons in (
        ("mousePressed", 0, 0, 4), ("mouseMoved", 36, -18, 4), ("mouseReleased", 36, -18, 0),
    ):
        devtools.call("Input.dispatchMouseEvent", {
            "type": action, "x": x + dx, "y": y + dy, "button": "middle", "buttons": buttons,
        })
    panned = chart_frame(devtools)
    pan_range = evaluate(devtools, f"{chart}.getRange()")
    if (not math.isclose(pan_range["xMax"] - pan_range["xMin"], zoom_span)
        or pan_range["xMin"] >= zoom_range["xMin"] or panned["line_y"] >= zoomed["line_y"] - 5):
        raise RuntimeError(f"Pointer pan failed: {zoom_range=}, {pan_range=}, {panned=}")

    width, height = round(bounds["width"] * 0.85), round(bounds["height"] * 0.8)
    evaluate(devtools, f"""Object.assign(document.querySelector('canvas').style,
        {{ width:'{width}px', height:'{height}px' }}); true""")
    resized = chart_frame(devtools)
    if (resized["bounds"]["bufferWidth"], resized["bounds"]["bufferHeight"]) != (width, height):
        raise RuntimeError(f"Chart framebuffer did not follow CSS resize to {width}x{height}: {resized}")
    modes = check_chart_controls(devtools, chart)
    scientific = check_scientific_chart(devtools, chart)
    invalid_range_error = evaluate(devtools, f"""(async () => {{
        await {chart}.dispose();
        const canvas = document.querySelector('canvas');
        canvas.removeAttribute('id');
        const {{createTerminChart2D}} = await import('./termin-web-chart2d.mjs');
        const remounted = await createTerminChart2D(canvas, {{backend:'{backend}'}});
        const next = remounted.addStem([0, 1], [1, 2]);
        for (const old of [__chartProbes.series, __chartProbes.removed]) {{
            let rejected = false;
            try {{ old.remove(); }} catch (error) {{ rejected = error instanceof Error; }}
            if (!rejected) throw Error("Old series handle was reused after remount");
        }}
        next.setStyle({{width: 3}});
        next.remove();
        const before = remounted.getRange();
        let invalidRangeError;
        try {{
            remounted.setRange({{...before, xMin:before.xMax}});
        }} catch (error) {{
            invalidRangeError = error;
        }}
        if (!(invalidRangeError instanceof Error) || !/range/i.test(invalidRangeError.message))
            throw new Error('Invalid chart range did not produce an actionable JS Error: ' + invalidRangeError);
        if (JSON.stringify(remounted.getRange()) !== JSON.stringify(before))
            throw new Error('Invalid chart range changed the previous range');
        remounted.setData([0, 1], [0, 1]);
        await remounted.dispose();
        if (canvas.id) throw new Error('Chart disposal left its generated canvas ID behind');
        return invalidRangeError.message;
    }})()""")
    return {"series_frames": frames, "zoom_range": zoom_range, "pan_range": pan_range, "scientific": scientific,
            "resized": resized, "invalid_range_error": invalid_range_error, "example_modes": modes}


def surface_frame(devtools: DevToolsSocket, *, check_axes: bool = False) -> tuple[dict, list[tuple[int, ...]]]:
    bounds, png = chart_screenshot(devtools)
    width, height, channels, rows = decode_png(png)
    samples = [tuple(row[i:i + 3]) for row in rows[::4] for i in range(0, width * channels, channels * 4)]
    # The native mesh uses a colormap. Grid lines, axes, labels and background are neutral.
    surface = [rgb for rgb in samples if max(rgb) - min(rgb) > 35]
    bins = {tuple(c >> 4 for c in rgb) for rgb in surface}
    if len(surface) < len(samples) * 0.02 or len(bins) < 6:
        raise RuntimeError(f"Missing 3D surface in {width}x{height} canvas: {len(surface)} colored samples, "
                           f"{len(bins)} colors; console={console_diagnostics(devtools)}")
    metrics = {"bounds": bounds, "mesh_samples": len(surface), "mesh_colors": len(bins)}
    if check_axes:
        background = Counter(samples).most_common(1)[0][0]
        if max(abs(a - b) for a, b in zip(background, (20, 23, 28), strict=True)) > 3:
            raise RuntimeError(f"RetainedChart3D background sRGB mismatch: {background}")
        # The default 3D grid is blue-gray; its tick and axis glyphs are brighter and neutral.
        grid = sum(90 <= r <= 125 and 0 < g - r < 14 and 10 < b - r < 33 for r, g, b in samples)
        glyphs = sum(min(rgb) >= 148 and max(rgb) - min(rgb) < 8 for rgb in samples)
        if grid < 30 or glyphs < 4:
            raise RuntimeError(f"Missing native 3D axes or labels in {width}x{height}: {grid=}, {glyphs=}")
        metrics.update(grid_samples=grid, glyph_samples=glyphs, background=background)
    return metrics, samples


def surface_change(before: list, after: list, action: str) -> int:
    changed = sum(max(abs(a - b) for a, b in zip(first, second, strict=True)) > 24
                  for first, second in zip(before, after, strict=True))
    if changed < len(before) * 0.01:
        raise RuntimeError(f"RetainedChart3D {action} changed just {changed} of {len(before)} sampled pixels")
    return changed


def check_scientific_chart3d(devtools: DevToolsSocket, chart: str) -> dict:
    def run(body):
        return scientific_script(devtools, chart, body)

    def red_pixels():
        points = chart_color_pixels(devtools)
        if len(points) < 150:
            raise RuntimeError(f"Missing native 3D lines, got {len(points)} red pixels")
        return points

    mesh_camera = run("""
        Object.assign(c.canvas.style, {width: "620px", height: "360px"});
        c.resize();
        p.axis = [-1, 0, 1];
        p.flat = new Float64Array(9);
        c.setMesh(p.axis, p.axis, p.flat, {fit: true,
            style: {rowStep: 2, columnStep: 2, color: red, hiddenLines: false}});
        c.reset();
        return c.getCamera();
    """)
    outline = red_pixels()
    # At the default 45° azimuth the row/column lines are oblique. Triangle
    # diagonals would draw a long horizontal or vertical line through a cell.
    run("""
        c.setMeshStyle({rowStep: 1, columnStep: 1, hiddenLines: true});
        reject(() => c.setMeshStyle({columnStep: 0}));
    """)
    mesh = red_pixels()
    aligned = max(max(Counter(point[axis] for point in mesh).values()) for axis in (0, 1))
    if len(mesh) < 1.4 * len(outline) or aligned > 24 or run("return c.getCamera()") != mesh_camera:
        raise RuntimeError(f"Unexpected mesh strides, diagonal or camera: {len(outline)=}, {len(mesh)=}, {aligned=}")
    updated = run("""
        c.setMesh(p.axis, p.axis, [0,0,0, 0,.5,0, 0,0,0]);
        reject(() => c.setMesh(p.axis, p.axis, p.flat.subarray(1)));
        reject(() => c.setMesh([0,2,1], p.axis, p.flat));
        return c.getCamera();
    """)
    if updated != mesh_camera or len(red_pixels() ^ mesh) < 100:
        raise RuntimeError("Mesh height replacement did not preserve the view and change the shape")

    waterfall_camera = run("""
        p.x = Array.from({length: 61}, (_, i) => (i - 30) / 10);
        p.y = [-3, -1.5, 0, 1.5, 3];
        p.z = p.y.flatMap(v => p.x.map(u => .8 * Math.sin(Math.PI * u / 3) ** 2));
        const before = JSON.stringify(c.getCamera());
        c.setWaterfall(p.x, p.y, p.z, {axis: "x", indices: [0, 2, 4], style: {color: red}});
        if (JSON.stringify(c.getCamera()) !== before)
            throw Error("Switching the display mode reset the camera");
        c.fit();
        return c.getCamera();
    """)
    lines = red_pixels()
    # Project onto the normal to X at the default elevation of 30° so that
    # three tilted two-peak profiles each occupy a separate band.
    bands = pixel_bands((round(y - .5 * x) for x, y in lines), gap=5)
    if len(bands) != 3 or any(sum(lo <= round(y - .5 * x) <= hi for x, y in lines) < 80 for lo, hi in bands):
        raise RuntimeError(f"Waterfall did not show three separate profiles: {bands=}, pixels={len(lines)}")
    run("""
        c.setWaterfall(p.x, p.y, p.z.map(v => v * .55));
        reject(() => c.setWaterfall(p.x, p.y, p.z.slice(1)));
        reject(() => c.setWaterfall(p.x, p.y, p.z, {coordinates: [8]}));
        reject(() => c.setMesh(p.x, p.y, new Float64Array(p.z.length).fill(Infinity)));
        c.render();
    """)
    replaced = red_pixels()
    if run("return c.getCamera()") != waterfall_camera or len(replaced ^ lines) < 200:
        raise RuntimeError("Waterfall replacement failed or changed the camera")
    run("""
        reject(() => c.setWaterfall(p.x, p.y, p.z, {indices: [0xffffffff]}));
        c.render();
    """)
    if replaced != red_pixels():
        raise RuntimeError("Invalid waterfall replacement changed the previous frame")
    orbited = run("""
        c.canvas.dispatchEvent(new KeyboardEvent("keydown", {key: "ArrowRight"}));
        return c.getCamera();
    """)
    after_orbit = red_pixels()
    if orbited["azimuth"] == waterfall_camera["azimuth"] or len(after_orbit ^ replaced) < 100:
        raise RuntimeError("Orbit after rejected waterfall data no longer works")
    changed = run("""
        c.setWaterfall(p.x, p.y, p.z, {axis: "x", coordinates: [-3, 0, 3]});
        c.selectProfiles({step: 2});
        c.setWaterfallStyle({filled: true, baseline: -.5, fillColor: [0, 1, 0]});
        return c.getCamera();
    """)
    fill = chart_color_pixels(devtools, 1)
    if changed != orbited or len(fill) < 1000 or len(red_pixels() ^ after_orbit) < 100:
        raise RuntimeError(f"Waterfall data/style after orbit lost the view or fill: {len(fill)=}, {changed=}")
    size = run("""
        c.selectProfiles({axis: "y", indices: [5, 30, 55]});
        Object.assign(c.canvas.style, {width: "570px", height: "330px"});
        c.resize();
        return [c.canvas.width, c.canvas.height];
    """)
    if size != [570, 330] or len(chart_color_pixels(devtools, 1)) < 100:
        raise RuntimeError(f"Waterfall did not follow profile direction or resize: {size}")
    run("c.setMesh(p.axis, p.axis, p.flat, {fit: true, style: {color: red}})")
    if chart_color_pixels(devtools, 1):
        raise RuntimeError("Stale filled profiles after switching back to mesh")
    run("c.setSurface(p.axis, p.axis, [0,0,0, 0,1,0, 0,0,0], {fit: true})")
    surface_frame(devtools)
    return {"mesh_outline_pixels": len(outline), "mesh_pixels": len(mesh), "profile_bands": bands,
            "fill_pixels": len(fill), "resized": size}


def check_chart3d(devtools: DevToolsSocket, url: str, backend: str) -> dict:
    chart = open_chart(devtools, url, backend, "Chart3D")
    first, original = surface_frame(devtools, check_axes=True)
    invalid_errors = evaluate(devtools, f"""(() => {{
        const errors = [];
        for (const z of [[0, 1, 2], [0, 1, Infinity, 0]]) {{
            try {{ {chart}.setSurface([0, 1], [0, 1], z); }}
            catch (error) {{ if (error instanceof Error && error.message) errors.push(error.message); }}
        }}
        {chart}.render();
        return errors;
    }})()""")
    _, after_invalid = surface_frame(devtools)
    if len(invalid_errors) != 2 or after_invalid != original:
        raise RuntimeError(f"Invalid 3D surface input was accepted or changed the previous frame: {invalid_errors}")

    # A non-square replacement grid exercises the layout of the packed axis and elevation data.
    evaluate(devtools, f"""(() => {{
        const x = Float64Array.from({{length: 31}}, (_, i) => (i - 15) / 7);
        const y = Array.from({{length: 17}}, (_, j) => (j - 8) / 5);
        {chart}.setSurface(x, y, y.flatMap(v => Array.from(x, u => Math.sin(2*u + v) + 0.5*v)), {{fit:true}});
    }})()""")
    updated, replacement = surface_frame(devtools)
    replaced_pixels = surface_change(original, replacement, "data replacement")
    camera = evaluate(devtools, f"{chart}.getCamera()")
    bounds = updated["bounds"]
    x, y = bounds["x"] + bounds["width"] / 2, bounds["y"] + bounds["height"] / 2
    for action, dx, dy, buttons in (
        ("mousePressed", 0, 0, 1), ("mouseMoved", 62, -28, 1), ("mouseReleased", 62, -28, 0),
    ):
        devtools.call("Input.dispatchMouseEvent", {
            "type": action, "x": x + dx, "y": y + dy, "button": "left", "buttons": buttons,
        })
    _, orbited = surface_frame(devtools)
    after_orbit = evaluate(devtools, f"{chart}.getCamera()")
    if all(math.isclose(camera[k], after_orbit[k]) for k in ("azimuth", "elevation")):
        raise RuntimeError(f"Pointer drag did not orbit the camera: {camera} -> {after_orbit}")
    orbit_pixels = surface_change(replacement, orbited, "orbit")

    devtools.call("Input.dispatchMouseEvent", {
        "type": "mouseWheel", "x": x, "y": y, "deltaX": 0, "deltaY": -160,
    })
    _, zoomed = surface_frame(devtools)
    after_zoom = evaluate(devtools, f"{chart}.getCamera()")
    if not (0 < after_zoom["distance"] < after_orbit["distance"]):
        raise RuntimeError(f"Wheel did not zoom the camera: {after_orbit} -> {after_zoom}")
    zoom_pixels = surface_change(orbited, zoomed, "zoom")

    width, height = round(bounds["width"] * 0.85), round(bounds["height"] * 0.8)
    evaluate(devtools, f"""Object.assign(document.querySelector('canvas').style,
        {{ width:'{width}px', height:'{height}px' }}); true""")
    resized, _ = surface_frame(devtools)
    if (resized["bounds"]["bufferWidth"], resized["bounds"]["bufferHeight"]) != (width, height):
        raise RuntimeError(f"3D chart framebuffer did not follow CSS resize to {width}x{height}: {resized}")

    evaluate(devtools, f"""(async () => {{
        await {chart}.dispose();
        const canvas = document.querySelector('canvas');
        canvas.removeAttribute('id');
        const {{createTerminChart3D}} = await import('./termin-web-chart3d.mjs');
        const again = await createTerminChart3D(canvas, {{backend:'{backend}'}});
        again.setSurface([0, 1, 2], [0, 1], [0, 1, 0, -1, 0, 1]);
        globalThis.__terminChart3D.chart = again;
    }})()""")
    remounted, _ = surface_frame(devtools)
    modes = check_chart_controls(devtools, chart, surface=True)
    scientific = check_scientific_chart3d(devtools, chart)
    evaluate(devtools, f"""(async () => {{
        await {chart}.dispose();
        if (document.querySelector('canvas').id) throw Error('Chart disposal left a generated canvas ID');
    }})()""")
    return {"initial": first, "replacement": updated, "resized": resized, "remounted": remounted,
            "invalid_errors": invalid_errors, "replaced_pixels": replaced_pixels,
            "orbit_pixels": orbit_pixels, "zoom_pixels": zoom_pixels, "scientific": scientific, "example_modes": modes}


def check_standalone_chart2d(devtools: DevToolsSocket, artifact: Path) -> dict:
    with offline_page(devtools, artifact) as url:
        chart = open_chart(devtools, url, None, "Chart2D")
        backend = evaluate(devtools, f"{chart}.backend")
        modes = check_chart_controls(devtools, chart)
        scientific = check_scientific_chart(devtools, chart)
        evaluate(devtools, f"{chart}.dispose()")
        return {"backend": backend, "example_modes": modes, "scientific": scientific}


def check_standalone_chart3d(devtools: DevToolsSocket, artifact: Path) -> dict:
    with offline_page(devtools, artifact) as url:
        chart = open_chart(devtools, url, None, "Chart3D")
        before, wave = surface_frame(devtools, check_axes=True)
        evaluate(devtools, "document.querySelector('#change-surface').click()")
        after, saddle = surface_frame(devtools)
        changed = surface_change(wave, saddle, "offline example button")
        backend = evaluate(devtools, f"{chart}.backend")
        modes = check_chart_controls(devtools, chart, surface=True)
        evaluate(devtools, f"{chart}.dispose()")
        return {"backend": backend, "initial": before, "replacement": after, "changed_samples": changed,
                "example_modes": modes}

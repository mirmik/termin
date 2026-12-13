"""Mount Port in a Chromium tab. Measure a live resize with and without emission."""
import argparse
from pathlib import Path
import json
import subprocess
import sys
from tempfile import TemporaryDirectory

REPO = Path.cwd()
sys.path.insert(0, str(REPO / "platform/termin-web-core/tests"))
from browser_smoke import chart_screenshot, decode_png, evaluate, offline_page, wait_for_viewer
from viewer_browser_smoke import viewer_browser

SIZES = [(960, 540), (540, 960), (540, 540), (960, 270), (960, 200), (960, 160),
         (960, 134), (960, 133), (960, 132), (960, 131), (960, 130), (960, 129), (960, 128),
         (960, 127), (960, 126), (960, 540)]
PICK = """(() => {
    const {host, input} = __terminViewer;
    const c = document.querySelector('#termin-canvas');
    const k = c.width / 960, dy = c.height / 2 - 270 * k;
    const id = "e8bb9e47-fc28-586e-b3b0-3976e3d3f690";
    let pixels = [];
    // The full box fits strictly inside [300,410] x [140,230] at 960 x 540.
    for (let j = Math.max(0, Math.floor(140*k+dy)); j < Math.min(c.height, 230*k+dy); j++)
        for (let i = Math.floor(300*k); i < 410*k; i++)
            if (host.pickEntity(i + .5, j + .5) === id) pixels.push(j*c.width + i);
    // Independently probe the tip of the lamp in pixel (361,0) in the narrow strip.
    const tip = [];
    if (c.width === 960 && c.height === 129) {
        for (let j = 0; j < 32; ++j) {
            let line = "";
            for (let i = 0; i < 32; ++i)
                line += host.pickEntity(361 + (i+.5)/32, (j+.5)/32) === id ? "1" : "0";
            tip.push(line);
        }
        for (const [x,y] of [[.5,.5], [.375,.125], [.875,.375], [.125,.625], [.625,.875]])
            tip.push(host.pickEntity(361 + x, y));
    }
    return {pixels, tip, resizes:input.metrics.resizes, frames:host.frameCount()};
})()"""


def resize(browser, width, height, density=None):
    scale = density or 1
    browser.call("Emulation.setDeviceMetricsOverride", {
        "width": width, "height": height, "deviceScaleFactor": scale, "mobile": False,
    })
    # A pure scale change need not fire window.resize in Chromium emulation.
    if density is not None:
        evaluate(browser, "__terminViewer.input.syncCanvasSize()")
    evaluate(browser, """new Promise(resolve => {
        const {host} = __terminViewer;
        const start = host.frameCount();
        let calls = 0;
        function tick() {
            if (++calls > 60 || host.frameCount() >= start + 3) resolve(true);
            else requestAnimationFrame(tick);
        }
        requestAnimationFrame(tick);
    })""")
    bounds, picture = chart_screenshot(browser, selector="#termin-canvas")
    if (bounds["bufferWidth"], bounds["bufferHeight"]) != (width * scale, height * scale):
        raise RuntimeError(f"resize to {width} x {height} failed: {bounds}")
    return picture


def record(browser, html, backend, out, tag):
    shots, hits = {}, {}
    with offline_page(browser, html) as url:
        url += "?backend=" + backend
        browser.call("Page.navigate", {"url": url})
        state = wait_for_viewer(browser, expected_url=url)
        if state["hostMetrics"]["graphicsBackend"] != backend:
            raise RuntimeError(f"wrong backend: {state}")
        frames = 0
        for w, h in SIZES:
            image = resize(browser, w, h)
            measured = evaluate(browser, PICK)
            if measured["frames"] <= frames:
                raise RuntimeError("frame counter stalled")
            frames = measured["frames"]
            pixels = measured["pixels"]
            key = f"{w}x{h}"
            if key in shots:
                if image != shots[key] or pixels != hits[key]["pixels"]:
                    raise RuntimeError("return to initial size did not reproduce the first frame")
                continue
            shots[key] = image
            hits[key] = {"pixels": pixels, "tip": measured["tip"]}
            print(backend, tag, key, len(pixels), "resizes", measured["resizes"], flush=True)
            if out is not None:
                (out / f"{backend}-{tag}-{key}.png").write_bytes(image)
        evaluate(browser, "__terminViewer.host.teardown().then(() => true)")
    return shots, hits


def difference(a, b):
    w, h, c, rows = decode_png(a)
    w2, h2, c2, other = decode_png(b)
    if (w, h, c) != (w2, h2, c2) or c not in (3, 4):
        raise RuntimeError("picture formats disagree")
    return [j * w + i for j in range(h) if rows[j] != other[j] for i in range(w)
            if rows[j][i*c:i*c+3] != other[j][i*c:i*c+3]]


def native(binary, projects, out, tag):
    package = projects / tag / "dist/linux/package"
    shots = {}
    for w, h in SIZES[:-1]:
        key = f"{w}x{h}"
        png = out / f"vulkan-{tag}-{key}.png"
        subprocess.run([binary, package, png, str(w), str(h)], check=True)
        shots[key] = png.read_bytes()
    return shots


def density_check(browser, projects, backend):
    # At every density the bottom corner of Beacon5 is in the first two
    # device rows. The third is a guard row. CSS size stays fixed.
    samples = {}
    for tag in ("lit", "dim"):
        with offline_page(browser, projects / f"{tag}.html") as url:
            url += "?backend=" + backend
            browser.call("Page.navigate", {"url": url})
            state = wait_for_viewer(browser, expected_url=url)
            if state["hostMetrics"]["graphicsBackend"] != backend:
                raise RuntimeError(f"wrong backend: {state}")
            for d in (1, 2, 3, 4):
                png = resize(browser, 960, 129, d)
                hits = evaluate(browser, """(() => {
                    const c = document.querySelector('#termin-canvas'), k = c.width / 960;
                    const pixels = [];
                    for (let j = 0; j < 3; ++j)
                        for (let i = 357*k; i < 364*k; ++i)
                            if (__terminViewer.host.pickEntity(i+.5, j+.5) === "e8bb9e47-fc28-586e-b3b0-3976e3d3f690")
                                pixels.push([i, j]);
                    return pixels;
                })()""")
                if tag == "lit":
                    samples[d] = (png, hits)
                else:
                    ref, expected = samples[d]
                    if hits != expected:
                        raise RuntimeError("changing the material changed a ray result")
                    print(backend, "DPR", d, "rays", hits, "changed", difference(ref, png))
            evaluate(browser, "__terminViewer.host.teardown().then(() => true)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("projects", type=Path, help="directory with lit.html and dim.html")
    parser.add_argument("--out", type=Path, help="new directory for captures and measurements")
    parser.add_argument("--postcard", type=Path, help="also render both Linux packages with this executable")
    parser.add_argument("--density", action="store_true", help="probe 960 x 129 CSS pixels at DPR 1..4 only")
    args = parser.parse_args()
    if args.density:
        with viewer_browser() as browser:
            for backend in ("webgpu", "webgl2"):
                density_check(browser, args.projects, backend)
        return
    if args.out:
        args.out.mkdir(parents=True)
    records = {}
    reference = None
    with viewer_browser() as browser:
        for backend in ("webgpu", "webgl2"):
            for tag in ("lit", "dim"):
                frames, hits = record(browser, args.projects / f"{tag}.html", backend, args.out, tag)
                if reference is None:
                    reference = hits
                elif hits != reference:
                    raise RuntimeError("different results for the same rays")
                records[backend, tag] = frames
    if args.postcard:
        with TemporaryDirectory() as tmp:
            for tag in ("lit", "dim"):
                records["vulkan", tag] = native(args.postcard, args.projects, args.out or Path(tmp), tag)

    results = {}
    for key, sample in reference.items():
        changes = {}
        for backend, tag in records:
            if tag == "lit":
                changes[backend] = difference(records[backend, tag][key], records[backend, "dim"][key])
        results[key] = {**sample, "changes": changes}
        print(key, "rays", len(sample["pixels"]), "changed", {k: len(v) for k, v in changes.items()})
        if sample["tip"]:
            print("32 x 32 rays:", sum(line.count("1") for line in sample["tip"][:32]))
            print("five probes:", *sample["tip"][32:])
    if args.out:
        (args.out / "results.json").write_text(json.dumps(results), encoding="utf-8")


if __name__ == "__main__":
    main()

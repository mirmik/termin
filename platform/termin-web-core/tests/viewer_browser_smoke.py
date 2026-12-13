"""Run a packaged Termin Web Viewer offline and check the first presented frames."""

import argparse
from contextlib import contextmanager
from pathlib import Path

from browser_smoke import (
    DevToolsSocket, chart_screenshot, chromium_page, console_diagnostics,
    decode_png, offline_page, wait_for_viewer,
)


@contextmanager
def viewer_browser():
    with chromium_page(
        "--ozone-platform=x11", "--enable-unsafe-webgpu", "--enable-unsafe-swiftshader",
        "--use-webgpu-adapter=swiftshader", "--use-gpu-in-tests",
    ) as devtools:
        devtools.call("Emulation.setDeviceMetricsOverride", {
            "width": 960, "height": 540, "deviceScaleFactor": 1, "mobile": False,
        })
        yield devtools


def check_viewer(devtools: DevToolsSocket, artifact: Path, backend: str, captures: Path | None):
    devtools.events.clear()
    with offline_page(devtools, artifact) as url:
        url += f"?backend={backend}"
        devtools.call("Page.navigate", {"url": url})
        try:
            first = wait_for_viewer(devtools, expected_url=url)
            bounds, image = chart_screenshot(devtools, selector="#termin-canvas")
            state = wait_for_viewer(devtools, expected_url=url)
        except RuntimeError as error:
            # The last queue error can obscure the original shader diagnostic.
            details = "\n".join(console_diagnostics(devtools))
            raise RuntimeError(f"{backend} failed to present:\n{details}\n{error}") from error
        errors = [line for line in console_diagnostics(devtools) if "[ERROR]" in line]
        for event in devtools.events:
            if event["method"] == "Runtime.exceptionThrown":
                errors.append(str(event["params"]["exceptionDetails"]))
            if event["method"] == "Log.entryAdded":
                text = event["params"]["entry"]["text"]
                if "GL_INVALID_" in text:
                    errors.append(text)
        if errors:
            raise RuntimeError(f"{backend} runtime errors: {errors}")
        if state["hostMetrics"]["graphicsBackend"] != backend or state["frames"] <= first["frames"]:
            raise RuntimeError(f"{backend}: wrong backend or frame counter stalled: {state}")
        width, height, _, _ = decode_png(image)
        if (width, height) != (bounds["bufferWidth"], bounds["bufferHeight"]):
            raise RuntimeError(f"{backend}: screenshot {width}x{height} disagrees with canvas {bounds}")
        if captures is not None:
            (captures / f"{backend}.png").write_bytes(image)
        return state


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("html", type=Path, help="standalone HTML from package:web:project or package:web:scene")
    parser.add_argument("--captures", type=Path, help="save a PNG of the canvas for each backend")
    parser.add_argument("--backend", choices=("webgpu", "webgl2"), help="only test this backend")
    args = parser.parse_args()
    if not args.html.is_file():
        parser.error(f"not a file: {args.html}")
    if args.captures:
        args.captures.mkdir(parents=True, exist_ok=True)
    with viewer_browser() as devtools:
        for backend in ([args.backend] if args.backend else ("webgpu", "webgl2")):
            state = check_viewer(devtools, args.html, backend, args.captures)
            size = state["hostMetrics"]["packageBytes"]
            print(f"{backend}: running, {state['frames']} frames, {size} package bytes", flush=True)


if __name__ == "__main__":
    main()

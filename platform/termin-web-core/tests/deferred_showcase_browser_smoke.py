"""Verify the strictly exported Deferred Prototype Showcase offline on WebGPU."""

import argparse
import subprocess
import tempfile
from pathlib import Path

from browser_smoke import (
    DevToolsSocket, analyze_png, available_port, chart_screenshot, console_diagnostics,
    evaluate, find_browser, offline_page, wait_for_page, wait_for_viewer,
)


def frame_probes(devtools):
    _, image = chart_screenshot(devtools, selector="#termin-canvas")
    return analyze_png(image, {
        "pbr_cube": (272, 255),
        "forward_cube": (474, 235),
        "pbr_shadow": (393, 270),
        "forward_shadow": (578, 252),
        "lit_left": (393, 345),
        "lit_right": (578, 332),
    })["probes"]


def check_showcase(devtools, artifact):
    with offline_page(devtools, artifact) as url:
        url += "?backend=webgpu"
        devtools.call("Page.navigate", {"url": url})
        state = wait_for_viewer(devtools, expected_url=url)
        if state["hostMetrics"]["graphicsBackend"] != "webgpu":
            raise RuntimeError(f"Expected WebGPU: {state}")
        lit = frame_probes(devtools)
        # Compare the directional light contribution on lit and shadowed areas
        # of the same PBR stage. The fill and ambient lighting stay enabled.
        evaluate(devtools, "__terminViewer.host.setLightEnabled('3a742402-6a1a-5d4c-9e4f-4e8adcd95542', false)")
        unlit = frame_probes(devtools)
        wait_for_viewer(devtools, expected_url=url)
        errors = [message for message in console_diagnostics(devtools) if "[ERROR]" in message]
        if errors:
            raise RuntimeError(f"WebGPU runtime errors: {errors}")

        r, g, b = lit["pbr_cube"]
        if r - max(g, b) < 70:
            raise RuntimeError(f"Missing orange PBR cube: {lit}")
        r, g, b = lit["forward_cube"]
        if min(g, b) - r < 70:
            raise RuntimeError(f"Missing cyan forward cube: {lit}")
        light_delta = {name: sum(rgb) - sum(unlit[name]) for name, rgb in lit.items()}
        if min(light_delta["lit_left"], light_delta["lit_right"]) < 65 or \
                max(abs(light_delta["pbr_shadow"]), abs(light_delta["forward_shadow"])) > 35:
            raise RuntimeError(f"Unexpected directional light contribution: {light_delta}, {lit=}, {unlit=}")
        return light_delta


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("html", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="termin-deferred-chromium-") as profile:
        port = available_port()
        with subprocess.Popen([
            find_browser(), "--no-sandbox", "--no-first-run", "--window-size=1024,768",
            "--enable-unsafe-webgpu", "--enable-unsafe-swiftshader", "--use-webgpu-adapter=swiftshader",
            "--use-gpu-in-tests", "--remote-allow-origins=*",
            f"--remote-debugging-port={port}", f"--user-data-dir={profile}", "about:blank",
        ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as browser:
            try:
                devtools = DevToolsSocket(wait_for_page(port, "about:blank")["webSocketDebuggerUrl"])
                try:
                    devtools.call("Page.enable")
                    devtools.call("Runtime.enable")
                    devtools.call("Emulation.setDeviceMetricsOverride", {
                        "width": 800, "height": 500, "deviceScaleFactor": 1, "mobile": False,
                    })
                    delta = check_showcase(devtools, args.html)
                    print(f"TERMIN_WEBGPU_DEFERRED_SHOWCASE_SMOKE_PASSED {delta}", flush=True)
                finally:
                    devtools.close()
            finally:
                browser.terminate()
                try:
                    browser.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    browser.kill()
                    browser.wait(timeout=5)


if __name__ == "__main__":
    main()

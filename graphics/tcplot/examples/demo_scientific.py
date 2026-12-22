"""Explore eight scientific plots, or capture all 22 variants without a window."""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import sys

import numpy as np

from termin.gui_native import OffscreenGuiComposition
from termin.image import write_png_rgba8_file
from termin.plot.gui_native.scientific_gallery import SCENARIOS, ScientificGallery


def _rgba8(pixels):
    """Encode the linear renderer output for ordinary sRGB viewers."""
    data = np.clip(pixels, 0, 1)
    rgb = data[..., :3]
    rgb[:] = np.where(rgb <= 0.0031308, 12.92 * rgb, 1.055 * rgb ** (1 / 2.4) - 0.055)
    return np.rint(data * 255).astype(np.uint8)


def _measurements(page):
    if page.scenario.key == "histogram":
        bins = page.series.bins
        return {
            "edges": [bins[0].left, *(b.right for b in bins)],
            "counts": [b.count for b in bins],
            "heights": [b.height for b in bins],
        }
    if page.scenario.key == "sections":
        return {"coordinates": [p.coordinate for p in page.series.profiles]}
    if page.scenario.key == "contour":
        return {"levels": page.series.levels.tolist()}
    return {}


def capture_gallery(output: Path, size: tuple[int, int]) -> None:
    output.mkdir(parents=True, exist_ok=True)
    application = OffscreenGuiComposition(width=size[0], height=size[1], continuous_rendering=False)
    gallery = None
    frames = []
    try:
        gallery = ScientificGallery(application.document, application.request_repaint)
        if not application.document.add_root(gallery.handle):
            raise RuntimeError("Failed to mount the scientific gallery")
        for scenario in SCENARIOS:
            for index, variant in enumerate(scenario.variants):
                page = gallery.show(scenario.key, index)
                application.request_repaint()
                if not application.render_frame():
                    raise RuntimeError(f"Failed to render {scenario.title} / {variant}")
                pixels = application.read_frame_rgba_float()
                if not np.isfinite(pixels).all() or np.ptp(pixels[..., :3]) < 0.05:
                    raise RuntimeError(f"Invalid frame for {scenario.title} / {variant}")
                path = output / f"{scenario.key}-{index + 1}.png"
                write_png_rgba8_file(path, _rgba8(pixels))
                frames.append({"file": path.name, "variant": variant, **_measurements(page)})
                print(path, flush=True)
        (output / "measurements.json").write_text(json.dumps(frames, indent=2, ensure_ascii=False) + "\n")
    finally:
        if gallery is not None:
            gallery.close()
        application.close()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--capture", type=Path, help="directory for PNG frames and native measurements")
    parser.add_argument("--plot", choices=[s.key for s in SCENARIOS], default="polar", help="initial tab")
    parser.add_argument("--variant", type=int, default=1, help="initial variant, starting at 1")
    parser.add_argument("--seconds", type=float, help="close after this interval (0 renders a single frame)")
    parser.add_argument("--width", type=int, default=1120)
    parser.add_argument("--height", type=int, default=680)
    args = parser.parse_args(argv)
    if args.width < 320 or args.height < 240:
        parser.error("minimum size is 320 × 240")
    if args.seconds is not None and (not math.isfinite(args.seconds) or args.seconds < 0):
        parser.error("--seconds must be a nonnegative finite value")
    size = (args.width, args.height)
    if args.capture is not None:
        capture_gallery(args.capture, size)
        return
    scenario = next(s for s in SCENARIOS if s.key == args.plot)
    if not 1 <= args.variant <= len(scenario.variants):
        parser.error(f"--variant for {args.plot} must be between 1 and {len(scenario.variants)}")

    # Isolated Python omits the script directory. Only the example's shared
    # window host is local. All plotting and GUI modules come from the SDK.
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from _host import run_demo

    def build(document):
        gallery = ScientificGallery(document)
        gallery.show(args.plot, args.variant - 1)
        return gallery

    run_demo(
        "tcplot — Scientific plots", build, size, second_limit=args.seconds,
        close_widget=ScientificGallery.close,
    )


if __name__ == "__main__":
    main()

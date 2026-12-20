"""CLI for comparing saved screenshots without starting Player."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

from . import compare_png


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="termin image-diff",
        description="Compare two PNGs in decoded 8-bit channel values and print JSON.",
        epilog="Exit codes: 0 within limits, 1 regression, 2 usage error, 125 comparison unavailable (git bisect skip).",
    )
    parser.add_argument("reference", type=Path, help="existing baseline PNG")
    parser.add_argument("actual", type=Path, help="new PNG to compare with the baseline")
    parser.add_argument("--mask", type=Path, help="exclude nonblack, nontransparent pixels in this PNG")
    parser.add_argument("--tolerance", type=int, default=0, help="allowed difference per channel, 0 to 255 (default 0)")
    parser.add_argument("--max-changed", type=float, default=0.0,
                        help="allowed fraction of changed pixels, 0 to 1 (default 0)")
    parser.add_argument("--ignore-alpha", action="store_true", help="compare RGB only, even for transparent pixels")
    parser.add_argument("-o", "--output", type=Path, help="write changes over a dim reference as PNG")
    args = parser.parse_args(argv)
    if not 0 <= args.max_changed <= 1:
        parser.error("--max-changed must be a fraction in [0, 1]")
    if not 0 <= args.tolerance <= 255:
        parser.error("--tolerance must be in [0, 255]")

    try:
        diff = compare_png(
            args.reference, args.actual, mask=args.mask, tolerance=args.tolerance,
            include_alpha=not args.ignore_alpha, output=args.output,
        )
    except (OSError, RuntimeError, ValueError) as error:
        print(f"termin image-diff: {error}", file=sys.stderr)
        return 125

    passed = diff.changed_fraction <= args.max_changed
    height, width = diff.changed.shape
    print(json.dumps({
        "passed": passed,
        "width": width,
        "height": height,
        "channels": "RGB" if args.ignore_alpha else "RGBA",
        "tolerance": args.tolerance,
        "max_changed": args.max_changed,
        "compared_pixels": diff.compared_pixels,
        "ignored_pixels": width * height - diff.compared_pixels,
        "changed_pixels": diff.changed_pixels,
        "changed_fraction": diff.changed_fraction,
        "changed_bounds": diff.changed_bounds,
        "max_delta": diff.max_delta,
        "mean_absolute_error": diff.mean_absolute_error,
    }))
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())

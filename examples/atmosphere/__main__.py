"""Launch the atmosphere experiments from the installed SDK."""

import argparse
import os
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("experiment", choices=("composition", "density", "clouds", "sunlight", "shadows", "courtyard",
                                               "reconstruction", "performance", "volumes", "lit"))
    parser.add_argument("output", type=Path, help="directory for frames and measurement results")
    parser.add_argument("--frames-per-leg", type=int, default=0,
                        help="also save the clouds flight as an interpolated PNG sequence")
    parser.add_argument("--sunlit", action="store_true", help="use scene lighting and shadows for the clouds flight")
    parser.add_argument("--samples", type=int, default=0, help="timed hardware frames per case after warmup")
    args = parser.parse_args()
    if args.samples and (args.samples < 1 or args.experiment not in ("shadows", "performance", "volumes", "lit")):
        parser.error("--samples needs shadows, volumes, lit or performance and a positive frame count")
    if args.frames_per_leg < 0 or (args.frames_per_leg and args.experiment not in ("clouds", "courtyard")):
        parser.error("--frames-per-leg needs clouds or courtyard and a positive frame count")
    if args.sunlit and args.experiment != "clouds":
        parser.error("--sunlit needs the clouds example")
    os.environ["TERMIN_BACKEND"] = "vulkan"
    from termin.graphics import backend_is_compiled

    if not backend_is_compiled("vulkan"):
        raise SystemExit(77)
    args.output.mkdir(parents=True, exist_ok=True)
    if args.experiment == "composition":
        from composition import run
    elif args.experiment == "lit":
        from lit_composition import run
        run(args.output, args.samples)
        return
    elif args.experiment == "volumes":
        from volumes import run
        run(args.output, args.samples)
        return
    elif args.experiment == "density":
        from density import run
    elif args.experiment == "reconstruction":
        from reconstruction import run
    elif args.experiment == "performance":
        from performance import run
        run(args.output, args.samples or 60)
        return
    elif args.experiment == "courtyard":
        from courtyard import run
        run(args.output, frames_per_leg=args.frames_per_leg)
        return
    elif args.experiment == "shadows":
        from cloud_shadows import benchmark, run
        if args.samples:
            benchmark(args.output, args.samples)
            return
    elif args.experiment == "sunlight":
        from sunlight import run
    else:
        from clouds import run
        run(args.output, frames_per_leg=args.frames_per_leg, sunlit=args.sunlit)
        return
    run(args.output)


if __name__ == "__main__":
    main()

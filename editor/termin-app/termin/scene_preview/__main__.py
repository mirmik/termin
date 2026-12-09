"""Shell interface for the scene preview API."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from . import _VIEWS, PreviewCamera, PreviewFrame, ScenePreviewError, list_debug_geometry, render_frames, show_preview


def _size(value: str) -> tuple[int, int]:
    try:
        width, height = (int(part) for part in value.lower().split("x"))
        if width > 0 and height > 0:
            return width, height
    except ValueError:
        pass
    raise argparse.ArgumentTypeError("size must be WIDTHxHEIGHT with positive integers")


def _debug_setting(value: str) -> tuple[str, bool]:
    stable_id, separator, state = value.partition("=")
    if not stable_id or (separator and state not in ("on", "off")):
        raise argparse.ArgumentTypeError("use ID, ID=on, or ID=off")
    return stable_id, state != "off"


def _find_project(scene: Path) -> Path:
    directory = scene.parent if scene.is_absolute() else Path.cwd()
    for candidate in (directory, *directory.parents):
        if any(path.is_file() for path in candidate.glob("*.terminproj")):
            return candidate
    raise ValueError("could not find a Termin project. Pass the project path with --project")


def _camera(args) -> PreviewCamera | str:
    lens = {
        "up": args.up,
        "projection": args.projection,
        "fov_y": args.fov_y,
        "ortho_size": args.ortho_size,
        "near_clip": args.near,
        "far_clip": args.far,
    }
    if (args.eye is None) != (args.target is None):
        raise ValueError("--eye and --target must be given together")
    if args.eye is None:
        if any(value is not None for value in lens.values()):
            raise ValueError("camera options require --eye and --target")
        return args.view or "perspective"
    if args.view:
        raise ValueError("choose a preset with --view or an explicit pose with --eye and --target")
    return PreviewCamera(args.eye, args.target, **{name: value for name, value in lens.items() if value is not None})


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="termin preview", description="Preview a saved source scene.")
    parser.add_argument("scene", type=Path, help="Project-relative or absolute .scene path, including external files")
    parser.add_argument("--project", type=Path, help=".terminproj file or project directory (default: discover)")
    output = parser.add_mutually_exclusive_group(required=True)
    output.add_argument("-o", "--output", type=Path, help="Destination .png file")
    output.add_argument("--window", action="store_true", help="Show the preview in a native window")
    output.add_argument("--list-debug", action="store_true", help="List registered debug geometry layers")
    parser.add_argument("--size", type=_size, default=(1280, 720), metavar="WIDTHxHEIGHT")
    parser.add_argument("--view", choices=_VIEWS, help="Automatically frame the scene (default: perspective)")
    parser.add_argument("--eye", type=float, nargs=3, metavar=("X", "Y", "Z"), help="World camera position")
    parser.add_argument("--target", type=float, nargs=3, metavar=("X", "Y", "Z"), help="World point to look at")
    parser.add_argument("--up", type=float, nargs=3, metavar=("X", "Y", "Z"), help="World up (default: 0 0 1)")
    parser.add_argument("--projection", choices=("perspective", "orthographic"))
    parser.add_argument("--fov-y", type=float, help="Vertical perspective field of view in degrees")
    parser.add_argument("--ortho-size", type=float, help="Half the height of the orthographic view")
    parser.add_argument("--near", type=float, help="Near clipping plane")
    parser.add_argument("--far", type=float, help="Far clipping plane")
    parser.add_argument("--debug", action="append", type=_debug_setting, default=[], metavar="ID[=on|off]",
                        help="Set a debug geometry layer (repeatable)")
    args = parser.parse_args(argv)

    try:
        scene = args.scene.expanduser()
        if args.project is None and scene.is_file():
            scene = scene.resolve()
        project = args.project or _find_project(scene)
        if args.list_debug:
            for layer in list_debug_geometry(project, scene):
                print(f"{layer.stable_id}\t{layer.display_name}")
        elif args.window:
            show_preview(project, scene, camera=_camera(args), size=args.size, debug_geometry=dict(args.debug))
        else:
            frame = PreviewFrame(args.output, _camera(args), args.size, dict(args.debug))
            print(render_frames(project, scene, [frame])[0])
    except (OSError, ValueError, ScenePreviewError) as error:
        print(f"termin preview: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

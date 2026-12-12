"""Print resource counts for Termin v4 manifests or package directories."""

import argparse
from collections import Counter
import json
from pathlib import Path


def describe(path: Path) -> None:
    directory = path.is_dir()
    manifest = path / "manifest.json" if directory else path
    package = json.loads(manifest.read_text(encoding="utf-8"))
    if package["version"] != 4:
        raise ValueError(f"{manifest}: expected package version 4")
    counts = Counter(item["type"] for item in package["resources"])
    print(f"{path}  ({package['entry_scene']})")
    for kind, count in sorted(counts.items()):
        print(f"  {kind:20}{count:5}")
    print(f"  {'total':20}{sum(counts.values()):5}")
    for pipeline in package["pipeline_shader_requirements"]:
        print(f"  {pipeline['scene']} / {pipeline['pipeline']}: {len(pipeline['variants'])} variants")
    print(f"  builtins: {len(package['builtin_shader_contract']['shaders'])}")
    if directory:
        files = [f for f in path.rglob("*") if f.is_file()]
        size = sum(f.stat().st_size for f in files)
        spirv = sum(f.suffix == ".spv" for f in files)
        print(f"  {len(files)} files ({spirv} SPIR-V), {size} bytes")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", type=Path)
    args = parser.parse_args()
    for path in args.paths:
        try:
            describe(path)
        except (OSError, ValueError, TypeError, KeyError) as error:
            parser.error(f"{path}: {error}")


if __name__ == "__main__":
    main()

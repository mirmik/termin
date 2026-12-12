"""Trace ELF extensions from a Linux build through CMake installation and the SDK.

Read the manifests and ELF files without loading any of the inspected modules.
Run with the SDK interpreter. The default output is JSON on stdout.
"""

from argparse import ArgumentParser
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
from zipfile import ZipFile

from termin_build.artifact_manifest import ArtifactManifest


def readelf(path, option):
    return subprocess.check_output(
        ["readelf", "-W", option, path], text=True, env={**os.environ, "LC_ALL": "C"}
    ).splitlines()


def sections(path):
    result = {}
    for line in readelf(path, "-S"):
        match = re.match(r"\s*\[\s*\d+\]\s+(\.\S+)\s+(\S+)\s+[\da-f]+\s+([\da-f]+)\s+([\da-f]+)", line)
        if match and match[2] != "NOBITS":
            result[match[1]] = (int(match[3], 16), int(match[4], 16))
    if ".text" not in result:
        raise ValueError(f"No .text in {path}")
    return result


def dynamic(path):
    return [line.strip() for line in readelf(path, "-d") if line.lstrip().startswith("0x")]


def needed(entries):
    return [line.split("[", 1)[1].split("]", 1)[0] for line in entries if "(NEEDED)" in line]


def different_runs(before, after):
    """Ranges of unequal bytes, zero-based offset and length."""
    runs = []
    for index, (old, new) in enumerate(zip(before, after, strict=True)):
        if old == new:
            continue
        if runs and sum(runs[-1]) == index:
            runs[-1][1] += 1
        else:
            runs.append([index, 1])
    return runs


def wheel_copies(sdk):
    manifest = json.loads((sdk / "wheels/termin-local-wheel-artifacts.json").read_bytes())
    copies = {}
    for row in manifest["wheels"]:
        archive = sdk / "wheels" / row["filename"]
        if hashlib.sha256(archive.read_bytes()).hexdigest() != row["sha256"]:
            raise ValueError(f"Stale wheel: {archive}")
        with ZipFile(archive) as wheel:
            for name in wheel.namelist():
                if ".cpython-" not in name or not name.endswith(".so"):
                    continue
                if name in copies:
                    raise ValueError(f"Duplicate wheel member: {name}")
                copies[name] = (archive.name, hashlib.sha256(wheel.read(name)).hexdigest())
    return copies


def inspect(sdk, build):
    source = ArtifactManifest.load(build / "termin-build-artifacts.json")
    target = ArtifactManifest.load(sdk / "termin-artifacts.json")
    if source.python_abi != target.python_abi:
        raise ValueError("Build and SDK use different Python ABIs")
    copies = wheel_copies(sdk)
    site = json.loads((sdk / "python-runtime-manifest.json").read_bytes())["site_packages"]
    graph = {}
    files = []
    for item in target.data["artifacts"]:
        name = item["extension"]
        a = source.resolve_extension(name, expected_target=item["target"])
        b = target.resolve_extension(name)
        raw, installed = a.path.read_bytes(), b.path.read_bytes()
        staged = list((build / "sdk-install-staging").rglob(b.path.name))
        if len(staged) != 1 or staged[0].read_bytes() != installed:
            raise ValueError(f"CMake installation differs for {name}: {staged}")
        wheel = None
        if "distribution" in item:
            member = b.path.relative_to(sdk / site).as_posix()
            wheel, wheel_hash = copies.pop(member)
            if wheel_hash != item["sha256"]:
                raise ValueError(f"Wheel and installation differ for {name}")

        layout = sections(a.path)
        if len(raw) != len(installed) or layout != sections(b.path):
            raise ValueError(f"Cannot align the two ELF layouts for {name}")
        old = dynamic(a.path)
        new = dynamic(b.path)
        if raw != installed:
            unchanged_old = [entry for entry in old if "(RUNPATH)" not in entry]
            unchanged_new = [entry for entry in new if "(RUNPATH)" not in entry]
            if unchanged_old != unchanged_new or old == new:
                raise ValueError(f"Expected only a RUNPATH edit in the dynamic table: {name}")
        diff = {}
        runs = different_runs(raw, installed) if raw != installed else []
        for offset, length in runs:
            for section, (start, size) in layout.items():
                if start <= offset and offset + length <= start + size:
                    diff.setdefault(section, []).append([offset, length])
                    break
            else:
                raise ValueError(f"Difference outside known sections for {name}, byte {offset}")
        for dependency in item["runtime_dependencies"]:
            key = dependency["name"]
            if key not in graph:
                graph[key] = needed(dynamic(sdk / dependency["path"]))
        row = {
            "name": name, "target": item["target"], "wheel": wheel,
            "size": len(raw), "path": item["path"], "stage": staged[0].relative_to(build).as_posix(),
            "before": a.metadata["sha256"], "after": item["sha256"],
            "sections": {key: layout[key] for key in (".text", ".dynstr", ".dynamic")},
            "changes": diff, "direct": needed(new),
        }
        files.append(row)
    if copies:
        raise ValueError(f"Extra native files in the wheels: {sorted(copies)}")
    return {
        "build": source.native_build_id, "sdk": target.native_build_id,
        "files": sorted(files, key=lambda row: row["name"]), "graph": dict(sorted(graph.items())),
    }


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, default=Path("sdk"))
    parser.add_argument("--build", type=Path, default=Path("build/Release"))
    parser.add_argument("--javascript", action="store_true", help="format the sample for the article")
    args = parser.parse_args()
    sample = inspect(args.sdk.resolve(), args.build.resolve())
    if args.javascript:
        print("const terminBinaries = {")
        print('  "build": "' + sample["build"] + '", "sdk": "' + sample["sdk"] + '",')
        print('  "files": [')
        print(",\n".join("    " + json.dumps(row, separators=(",", ":")) for row in sample["files"]))
        print('  ],\n  "graph": {')
        print(",\n".join(f"    {json.dumps(key)}: {json.dumps(value)}"
                         for key, value in sample["graph"].items()))
        print("  }\n};")
    else:
        print(json.dumps(sample, indent=2))


if __name__ == "__main__":
    main()

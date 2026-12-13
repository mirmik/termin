"""Inspect a trusted APK in a Termin build profile's apk/ directory."""

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct
import zipfile


def count_entities(rows):
    return sum(1 + count_entities(item.get("children", [])) for item in rows)


def count_shader_sources(name, data):
    if len(data) < 20 or len(data) % 4:
        raise ValueError(f"incomplete SPIR-V: {name}")
    words = struct.unpack(f"<{len(data) // 4}I", data)
    if words[0] != 0x07230203:
        raise ValueError(f"invalid SPIR-V magic: {name}")
    start = 5
    sources = 0
    while start < len(words):
        count, opcode = divmod(words[start], 1 << 16)
        if count == 0 or start + count > len(words):
            raise ValueError(f"invalid instruction at word {start}: {name}")
        if opcode == 3:  # OpSource
            sources += 1
        start += count
    return sources


def describe_shaders(archive, assets):
    stages = Counter()
    sources = 0
    for name in sorted(assets):
        if not name.endswith(".spv"):
            continue
        sources += count_shader_sources(name, archive.read("assets/" + name))
        sidecar = name + ".layout.json"
        if sidecar in assets:
            layout = json.loads(archive.read("assets/" + sidecar))
            stages[layout["language"], layout["stage"]] += 1
        else:
            stages["?", "no layout"] += 1
    if stages:
        print(f"SPIR-V: {sum(stages.values())} modules, {sources} OpSource instructions")
        for (language, stage), n in sorted(stages.items()):
            print(f"  {language}  {stage}  {n}")


def describe(apk, package):
    with zipfile.ZipFile(apk) as archive:
        files = [item.filename for item in archive.infolist() if not item.is_dir()]
        repeated = [name for name, count in Counter(files).items() if count > 1]
        if repeated:
            raise ValueError(f"duplicate archive members: {repeated}")
        libraries = Counter()
        for name in files:
            if name.startswith("lib/") and name.endswith(".so"):
                _, abi, _ = name.split("/")
                with archive.open(name) as stream:
                    header = stream.read(20)
                if header[:4] != b"\x7fELF" or header[5:6] != b"\x01" or len(header) < 20:
                    raise ValueError(f"expected a little-endian ELF file: {name}")
                machine, = struct.unpack_from("<H", header, 18)
                libraries[abi, machine] += 1
        for (abi, machine), n in sorted(libraries.items()):
            print(f"{abi}  e_machine={machine}  {n} libraries")

        assets = {name[7:] for name in files if name.startswith("assets/")}
        raw = archive.read("assets/manifest.json")
        manifest = json.loads(raw)
        print(f"manifest v{manifest['version']}  sha256={hashlib.sha256(raw).hexdigest()}")
        entry = manifest["entry_scene"]
        records = [s for s in manifest["scenes"] if s["identity"] == entry]
        if len(records) != 1:
            raise ValueError(f"expected exactly one entry scene: {entry}")
        scene = json.loads(archive.read("assets/" + records[0]["path"]))
        print(f"{entry}  {count_entities(scene['entities'])} entities  "
              f"{len(manifest['resources'])} resources")

        describe_shaders(archive, assets)
        index = "termin_asset_index.txt"
        if index in assets:
            listed = archive.read("assets/" + index).decode().splitlines()
            if listed != sorted(assets - {index}):
                raise ValueError("the XR index disagrees with the APK")
            print(f"XR index: {len(listed)} entries")

        if not (package / "manifest.json").is_file():
            raise ValueError(f"missing exported package at {package}")
        total = count = 0
        for path in sorted(package.rglob("*")):
            if not path.is_file():
                continue
            name = path.relative_to(package).as_posix()
            data = path.read_bytes()
            if name not in assets or data != archive.read("assets/" + name):
                raise ValueError(f"missing or different in APK: {name}")
            assets.remove(name)
            total += len(data)
            count += 1
        print(f"{count} identical files  {total} bytes before compression")
        print("extra assets:", ", ".join(sorted(assets)) or "-")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apk", type=Path)
    parser.add_argument("--package", type=Path, help="override the sibling package/ directory")
    args = parser.parse_args()
    try:
        describe(args.apk, args.package or args.apk.parent.parent / "package")
    except (OSError, KeyError, TypeError, ValueError, zipfile.BadZipFile) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()

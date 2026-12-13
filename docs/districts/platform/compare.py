"""Compare the contents of trusted Termin builds. Run from the repository root."""
import argparse
import base64
import gzip
import hashlib
import json
from pathlib import Path
import sys
import zipfile

sys.path.insert(0, str(Path.cwd() / "docs/platform/harbor"))
sys.path.insert(0, str(Path.cwd() / "docs/engine/reader"))
from contents import Contents
from inspect_blob import inspect


def files(path):
    if path.is_dir():
        return {p.relative_to(path).as_posix(): p.read_bytes() for p in path.rglob("*") if p.is_file()}
    if path.suffix == ".apk":
        with zipfile.ZipFile(path) as archive:
            return {key[7:]: archive.read(key) for key in archive.namelist()
                    if key.startswith("assets/") and not key.endswith("/")}
    if path.suffix == ".html":
        page = Contents()
        page.feed(path.read_text(encoding="utf-8"))
        page.close()
        data = gzip.decompress(base64.b64decode(page.assets["scene.trpkg"], validate=True))
    else:
        data = path.read_bytes()
    start, entries = inspect(data)
    result = {}
    for entry in entries:
        begin = start + entry["offset"]
        result[entry["path"]] = data[begin:begin + entry["size"]]
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("builds", type=Path, nargs="+", help="package directory, .trpkg, .html or .apk")
    args = parser.parse_args()
    common = None
    for path in args.builds:
        table = files(path)
        doc = json.loads(table["manifest.json"])
        scene, = [s for s in doc["scenes"] if s["identity"] == doc["entry_scene"]]
        data = table[scene["path"]]
        print(path.name, len(table), "files;", scene["path"], len(data), "bytes")
        print("  sha256", hashlib.sha256(data).hexdigest())
        if common is None:
            common = table
        else:
            common = {key: value for key, value in common.items() if table.get(key) == value}
    print("Identical by name and contents:", len(common), "files,", sum(map(len, common.values())), "bytes")


if __name__ == "__main__":
    main()

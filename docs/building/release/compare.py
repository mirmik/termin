"""Compare member paths, file contents, permissions and link targets in two Linux SDKs."""

import argparse
import hashlib
from pathlib import Path
import subprocess
import tarfile


def digest(stream):
    value = hashlib.sha256()
    for chunk in iter(lambda: stream.read(1024 * 1024), b""):
        value.update(chunk)
    return value.hexdigest()


def inventory(path):
    entries = {}
    with subprocess.Popen(["zstd", "-dc", "--", str(path)], stdout=subprocess.PIPE) as unpack:
        with unpack.stdout as stream:
            with tarfile.open(fileobj=stream, mode="r|") as archive:
                for member in archive:
                    name = member.name.removeprefix("./")
                    if name in entries:
                        raise ValueError(f"{path}: duplicate member {name}")
                    value = member.linkname
                    if member.isfile():
                        with archive.extractfile(member) as content:
                            value = digest(content)
                    entries[name] = (member.type, member.mode, value)
            # tarfile can stop at an end marker before zstd has written all padding.
            while stream.read(65536):
                pass
        if unpack.wait():
            raise RuntimeError(f"Unable to decompress {path}")
    return entries


def compare(first, second):
    a, b = inventory(first), inventory(second)
    print(f"{first}: {len(a)}")
    print(f"{second}: {len(b)}")
    changed = 0
    for name in sorted(a.keys() | b.keys()):
        if a.get(name) != b.get(name):
            print("+" if name not in a else "-" if name not in b else "!", name)
            changed += 1
    print(f"Changed: {changed}")
    return int(changed > 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("first", type=Path)
    parser.add_argument("second", type=Path)
    args = parser.parse_args()
    raise SystemExit(compare(args.first, args.second))

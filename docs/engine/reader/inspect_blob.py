"""Print byte ranges in a TRPKG01 file. Offsets in this listing include the header."""
import argparse
import hashlib
import json
from pathlib import Path
import struct


def inspect(blob: bytes) -> tuple[int, list[dict]]:
    if len(blob) < 12 or blob[:8] != b"TRPKG01\n":
        raise ValueError("expected TRPKG01")
    start = 12 + struct.unpack_from("<I", blob, 8)[0]
    if start > len(blob):
        raise ValueError("truncated index")
    index = json.loads(blob[12:start])
    if index["version"] != 1:
        raise ValueError("expected index version 1")
    cursor = start
    for row in index["entries"]:
        end = cursor + row["size"]
        if start + row["offset"] != cursor or end < cursor or end > len(blob):
            raise ValueError(f"invalid range for {row['path']}")
        if hashlib.sha256(blob[cursor:end]).hexdigest() != row["sha256"]:
            raise ValueError(f"wrong SHA-256 for {row['path']}")
        cursor = end
    if cursor != len(blob):
        raise ValueError("unindexed trailing bytes")
    return start, index["entries"]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path)
    parser.add_argument("--javascript", action="store_true", help="emit the data for the article")
    args = parser.parse_args()
    blob = args.file.read_bytes()
    start, entries = inspect(blob)
    if args.javascript:
        print("// Generated from port.trpkg by inspect_blob.py --javascript")
        print(f"const terminPortIndex = {{start: {start}, length: {len(blob)}, entries: [")
        for entry in entries:
            print("  " + json.dumps(entry, sort_keys=True) + ",")
        print("]};")
        return
    print(f"{'start':>9} {'end':>9}  path  (end excluded)")
    print(f"{0:9} {start:9}  [TRPKG01 + index]")
    for entry in entries:
        offset = start + entry["offset"]
        print(f"{offset:9} {offset + entry['size']:9}  {entry['path']}")


if __name__ == "__main__":
    main()

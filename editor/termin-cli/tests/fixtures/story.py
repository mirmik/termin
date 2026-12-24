"""Sample project generator. All paths are relative to the project root."""

import json
from pathlib import Path
import sys


def main():
    print("Preparing story")
    source = Path("pilot.talk")
    lines = source.read_text(encoding="utf-8").splitlines()
    for number, line in enumerate(lines, start=1):
        if not line.strip():
            print(f"{source}:{number}: empty line", file=sys.stderr)
            return 23

    output = Path("story.json")
    content = json.dumps({"lines": lines}).encode("utf-8")
    if not output.exists() or output.read_bytes() != content:
        output.write_bytes(content)
    return 0


if __name__ == "__main__":
    sys.exit(main())

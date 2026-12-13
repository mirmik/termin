"""Bundle the two independent traces for the article without fetching files at runtime."""

import argparse
import csv
import json
from pathlib import Path


def load(source: Path, mode: str):
    directory = source / mode
    ready = json.loads((directory / "send.ready").read_text(encoding="utf-8"))
    sent = (directory / "send.csv").read_bytes().decode("ascii")
    seen = (directory / "window.csv").read_bytes().decode("ascii")
    if ready["driver"] != "x11" or ready["requested_mode"] != mode:
        raise ValueError(f"{mode}: wrong sender metadata")
    frames = list(csv.DictReader(sent.splitlines()))
    if not frames or any(int(row["serial"]) != n for n, row in enumerate(frames)):
        raise ValueError(f"{mode}: the sender's sequence is incomplete")
    total = 0
    previous = None
    for i, row in enumerate(csv.DictReader(seen.splitlines())):
        code = int(row["top"])
        if not (0 <= code < 256 and code + int(row["bottom"]) == 255 and
                20 + 3 * code == int(row["left"]) and int(row["width"]) == 8):
            raise ValueError(f"{mode}: invalid code or stripe in sample {i}")
        if previous is None:
            total = code
        else:
            total += (code - previous + 128) % 256 - 128
        previous = code
    if not 256 <= total < len(frames):
        raise ValueError(f"{mode}: expected a complete wrap within the sender's trace")
    return {"ready": ready, "sent": sent, "seen": seen}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    directory = parser.parse_args().source
    pair = {mode: load(directory, mode) for mode in ("vsync", "immediate")}
    print("window.terminOrderData = " + json.dumps(pair, separators=(",", ":")))

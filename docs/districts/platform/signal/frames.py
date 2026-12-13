"""Store the RGB readings of a Port resize test in independently compressed frames."""
import argparse
from collections import Counter
import base64
import gzip
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path.cwd() / "platform/termin-web-core/tests"))
from browser_smoke import decode_png


def rgb(path, width, height):
    w, h, c, rows = decode_png(path.read_bytes())
    if (w, h) != (width, height) or c not in (3, 4):
        raise ValueError(f"{path}: unexpected image format")
    data = b"".join(rows)
    if c == 3:
        return data
    pixels = bytearray(data)
    del pixels[3::4]
    return bytes(pixels)


# A small RGB table around the lamp suffices for the three magnifiers.
# Counts, on the other hand, always refer to the entire framebuffer.
def patch(data, y):
    return b"".join(data[(j * 960 + 300) * 3:(j * 960 + 423) * 3] for j in range(y, y + 65))


def record(directory, readings):
    samples = bytearray()
    frames = []
    for key, entry in readings.items():
        w, h = map(int, key.split("x"))
        if w != 960:
            continue
        top = max(0, h // 2 - 124)
        counts = []
        for backend in ("webgpu", "webgl2", "vulkan"):
            a, b = [rgb(directory / f"{backend}-{t}-{key}.png", w, h) for t in ("lit", "dim")]
            samples.extend(patch(a, top))
            samples.extend(patch(b, top))
            hist = Counter(max(abs(a[p*3+c] - b[p*3+c]) for c in range(3))
                           for p in entry["changes"][backend])
            if hist[0]:
                raise ValueError(f"{backend} {key}: identical RGB at a reported change")
            counts.append([hist.total(), hist.total() - hist[1]])
        frames.append([h, len(entry["pixels"]), counts])
    return frames, samples


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="directory made by measure.py with --postcard and --out")
    args = parser.parse_args()
    readings = json.loads((args.directory / "results.json").read_text(encoding="utf-8"))
    frames, samples = record(args.directory, readings)
    print("// RGB8 readings from measure.py, packed by frames.py")
    print("const portSignals = {")
    print("  // Height, centre hits and counts of changed RGB triples at thresholds 0 and 1.")
    print("  frames: [")
    for frame in frames:
        print("    " + json.dumps(frame) + ",")
    print("  ],")
    print("  // WebGPU, WebGL2, Vulkan. Each pair is the same scene with emission 1.65 and 0.")
    print("  rgb: [")
    data = base64.b64encode(gzip.compress(samples, mtime=0)).decode("ascii")
    for i in range(0, len(data), 132):
        print(f'    "{data[i:i+132]}",')
    print('  ].join("")')
    print("};")


if __name__ == "__main__":
    main()

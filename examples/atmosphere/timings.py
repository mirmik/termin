"""Opt-in Vulkan pass timing for the reproducible atmosphere experiments."""

from collections import defaultdict
from hashlib import sha256
from pathlib import Path
import subprocess

import numpy as np


WARMUP = 16


def fingerprint(frame, samples, size):
    if frame.adapter[2]:
        raise RuntimeError(f"GPU benchmark requires a hardware adapter, got {frame.adapter[0]}")
    root = Path(__file__).resolve().parents[2]
    digest = sha256()
    # Record the actual experiment even with an uncommitted source tree.
    for pattern in (
        "examples/atmosphere/*.py", "graphics/termin-graphics/resources/builtin_shaders/*.slang",
        "engine/termin-render-passes/src/*atmosphere*", "engine/termin-render-passes/src/*cloud_shadow*",
        "engine/termin-render-passes/src/*fog_composition*", "engine/termin-render-passes/src/shadow_bindings.hpp",
        "engine/termin-render-passes/include/termin/render/*atmosphere*", "engine/termin-render/src/tc_atmosphere.c",
        "engine/termin-render-passes/include/termin/render/*cloud_shadow*",
        "engine/termin-stdlib/python/termin/stdlib/resources/pipelines/*.pipeline",
    ):
        for path in sorted(root.glob(pattern)):
            digest.update(path.relative_to(root).as_posix().encode() + b"\0")
            digest.update(sha256(path.read_bytes()).digest())
    return {
        "adapter": frame.adapter[0], "driver": frame.adapter[1], "size": size,
        "revision": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root, text=True).strip(),
        "experiment_sha256": digest.hexdigest(), "samples": samples, "warmup": WARMUP,
        "unit": "ms", "timing": "Vulkan GPU timestamp pairs, serialized physical passes",
    }


def measure(frame, graph, samples, advance):
    """No readback, file IO or CPU time in the reported timestamp ranges."""
    series = defaultdict(list)
    for index in range(-WARMUP, samples):
        advance(index)
        timings = []
        frame(graph, timings=timings, readback=False)
        if not timings or any(not np.isfinite(ms) or ms < 0 for _, ms in timings):
            raise RuntimeError(f"Bad GPU capture {timings}")
        if index < 0:
            continue
        row = defaultdict(float)
        for label, ms in timings:
            row[label] += ms
        # Nested measurements are already included in their parent.
        row["sum"] = sum(value for label, value in row.items() if " / " not in label)
        for label, ms in row.items():
            series[label].append(ms)
    if any(len(values) != samples for values in series.values()):
        raise RuntimeError("Physical pass schedule changed during measurement")
    return {key: {"median": float(np.median(values)), "p95": float(np.percentile(values, 95))}
            for key, values in series.items()}

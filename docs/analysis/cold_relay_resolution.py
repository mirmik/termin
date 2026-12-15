"""Compare the first pipeline plan, artifact reads and owner timings in --repeat captures."""

import argparse
import ast
import csv
import sys
from collections import Counter
from pathlib import Path

from cold_relay_pipelines import pipeline_lines, rows
from cold_relay_vulkan import sections


def descriptors(path):
    # Includes stage entry points, hashes of the actual module bytes, layouts,
    # target formats, render state and registry version, without local handles.
    return Counter(line for line in path.read_text(errors="replace").splitlines() if line.startswith("ASYNC\t"))


def report(path, reference):
    if descriptors(path) != reference or list(rows(path)):
        raise ValueError(f"{path}: different pipeline descriptors or synchronous creation in the mission")
    timings = sections(path.with_suffix(".tree"))
    marks, calls = [], []
    prepared = set()
    frame = None
    workers = 0
    compiler_calls = 0
    enter = 5  # Four startup frames and the level selection page.
    for line in pipeline_lines(path):
        if line.startswith("MARK "):
            mark = ast.literal_eval(line[5:])
            if mark["i"] != len(marks):
                raise ValueError(f"{path}: missing frame")
            marks.append(mark)
        elif line.startswith("PREPARED\t"):
            prepared.add(line.split("\t")[1])
        elif line.startswith("SHADER ") and len(marks) >= enter:
            _, pid, tid, *_ = line.split()
            if pid == tid:
                raise ValueError(f"{path}: shader compiler started on the window thread")
            compiler_calls += 1
        elif line.startswith("RESOLVE\t") and frame is None:
            _, kind, total, ensure, stages, loads, version, _ = line.split("\t", 7)
            if int(loads) and version not in prepared:
                raise ValueError(f"{path}: unprepared shader {version}")
            calls.append((int(kind), float(total), float(ensure), float(stages), int(loads), version))
        elif line.startswith("CACHE_PREPARE\t") and frame is None:
            frame = len(marks)
            cache_ms = float(line.split("\t")[1])
        elif line.startswith("WORKER\t"):
            if int(line.split("\t")[-1]):
                raise ValueError(f"{path}: worker failure")
            workers += 1
    mission = [m for m in marks if m["scene"].endswith("/ColdRelay.scene")]
    if (frame is None or not calls or not prepared or len(mission) != 40 or
            workers != sum(reference.values()) or frame >= mission[0]["i"]):
        raise ValueError(f"{path}: incomplete first entry or worker trace")
    profile = timings[frame]

    def poll(i):
        return (marks[i + 1]["post_poll"] - marks[i]["post_poll"]) * 1000

    result = {
        "run": path.stem, "frame": frame, "keys": len(calls), "worker_pipelines": workers,
        "worker_compiler_calls": compiler_calls,
        "programs_reloaded": len({r[5] for r in calls if r[4]}), "stage_reads": sum(r[4] for r in calls),
        "stage_ms": sum(r[3] for r in calls), "ensure_ms": sum(r[2] for r in calls),
        "resolve_ms": sum(r[1] for r in calls), "cache_prepare_ms": cache_ms,
    }
    for kind, name in enumerate(("exact", "material", "position", "position_normal", "fullscreen")):
        group = [r for r in calls if r[0] == kind]
        result[name + "_keys"] = len(group)
        result[name + "_ms"] = sum(r[1] for r in group)
    result.update(
        resolution_ms=profile["Scene pipeline resolution"], preparation_ms=profile["Scene pipeline preparation"],
        upload_ms=profile["Scene resource upload"], poll_ms=poll(frame),
        menu_poll_max_ms=max(poll(i) for i in range(enter, mission[0]["i"])),
        enter_1_ms=1000 * (mission[0]["returned"] - marks[enter]["start"]),
        enter_20_ms=1000 * (mission[19]["returned"] - marks[enter]["start"]),
        first_cpu_ms=timings[mission[0]["i"]]["cpu"], repeat_cpu_ms=timings[mission[20]["i"]]["cpu"],
    )
    return {k: round(v, 6) if isinstance(v, float) else v for k, v in result.items()}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, required=True, help="ordinary run with full pipeline preparation")
    parser.add_argument("logs", nargs="+", type=Path)
    args = parser.parse_args()
    expected = descriptors(args.reference)
    if not expected or any(n != 1 for n in expected.values()):
        parser.error("empty or duplicated reference plan")
    results = [report(path, expected) for path in args.logs]
    writer = csv.DictWriter(sys.stdout, results[0], lineterminator="\n")
    writer.writeheader()
    writer.writerows(results)

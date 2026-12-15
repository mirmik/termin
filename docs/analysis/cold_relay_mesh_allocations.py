"""Join PROBE_MESH_MEMORY requests, VMA calls and first copies for one ordinary entry."""

import argparse
import csv
import sys
from pathlib import Path

from cold_relay_vulkan import TRANSITION_COLUMNS, sections, transition, upload_summary


def allocations(path):
    # A synchronous VMA call precedes MESH_REQUEST. A worker can finish after
    # the owner's MARK. Attribute SDL intervals only to the owner's request.
    frame = 0
    requests, active, native, bindings = {}, {}, {}, {}
    clean = False
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("MARK "):
            frame += 1
        elif line.startswith("MESH_REQUEST "):
            _, handle, index, gen, version, kind, size, name = line.split(maxsplit=7)
            requests[handle] = dict(run=path.stem, frame=frame, index=index, generation=gen,
                                    version=version, kind=kind, size=int(size), name=name)
        elif line.startswith("MESH_BEGIN "):
            active[line.split()[1]] = {}
        elif line.startswith("DRIVER_ALLOC "):
            _, memory, tid, size, wall, cpu, programs = line.split()
            if tid in active:
                active[tid][memory] = (int(size), float(wall), float(cpu), int(programs))
        elif line.startswith("MESH_ALLOC "):
            _, buffer, memory, tid, owner, size, aligned, category, dedicated, block, elapsed = line.split()
            calls = active.pop(tid)
            new, wall, cpu, programs = calls.pop(memory, (0, 0, 0, 0))
            if calls or (new and new != int(block)):
                raise ValueError(f"{path}: unmatched driver allocation for {buffer}")
            native[buffer] = dict(requested=int(size), allocated=int(aligned), memory_type=int(category),
                                  dedicated=int(dedicated), block_bytes=int(block), owner=int(owner),
                                  create_ms=float(elapsed), new_bytes=new, driver_ms=wall, thread_ms=cpu,
                                  concurrent_pipelines=programs)
        elif line.startswith("MESH_BIND "):
            _, handle, buffer = line.split()
            bindings[handle] = native.pop(buffer)
        elif line.startswith("FINAL_VMA "):
            clean = line.split()[1:3] == ["0", "0"]
    if active or native or requests.keys() != bindings.keys() or not clean:
        raise ValueError(f"{path}: incomplete mesh trace or outstanding allocations")
    for handle, request in requests.items():
        info = bindings[handle]
        if info.pop("requested") != request["size"]:
            raise ValueError(f"{path}: wrong buffer size for handle {handle}")
        yield request | info


def report(path, details):
    summary = upload_summary(path, allocations=True)
    frames = {}
    for data in transition(path):
        row = dict(zip(TRANSITION_COLUMNS, data, strict=True))
        if row["scene"] == "ColdRelay":
            break
        frames[row["frame"]] = row
    buffers = list(allocations(path))
    if (sum(b["size"] for b in buffers) != summary["queued_mesh_bytes"] or
            sum(b["allocated"] for b in buffers) != summary["mesh_destination_bytes"]):
        raise ValueError(f"{path}: allocations do not match the queue")
    for b in buffers:
        row = frames[b["frame"]]
        b.update(request_poll_ms=row["next_poll_ms"], request_upload_ms=row["upload_ms"],
                 request_copied_bytes=row["queued_mesh_bytes"])
        if details:
            yield b
    if details:
        return
    large = {b["frame"] for b in buffers if b["size"] >= 16 << 20}
    copies = {i for i, row in frames.items() if row["queued_mesh_bytes"]}
    profiles = sections(path.with_suffix(".tree"))
    peak = max(copies, key=lambda i: frames[i]["next_poll_ms"], default=None)
    result = {k: summary[k] for k in (
        "run", "enter_1_ms", "enter_20_ms", "cpu_1_ms", "switch_poll_ms", "menu_poll_max_ms",
        "queued_bytes", "queued_mesh_bytes", "mesh_destination_bytes", "activation_buffer_bytes",
        "staging_peak_bytes", "block_peak_bytes", "rss_peak_kib")}
    yield result | {
        "first_copy_ms": frames[min(copies)]["returned_ms"] if copies else "",
        "last_copy_ms": frames[max(copies)]["returned_ms"] if copies else "",
        "last_menu_ms": frames[max(frames)]["returned_ms"],
        "worker_buffers": sum(not b["owner"] for b in buffers),
        "driver_calls": sum(bool(b["new_bytes"]) for b in buffers),
        "driver_max_ms": max((b["driver_ms"] for b in buffers), default=0),
        "owner_create_max_ms": max((b["create_ms"] for b in buffers if b["owner"]), default=0),
        "large_upload_max_ms": max((frames[i]["upload_ms"] for i in large), default=0),
        "large_poll_max_ms": max((frames[i]["next_poll_ms"] for i in large), default=0),
        "copy_poll_max_ms": frames[peak]["next_poll_ms"] if copies else 0,
        "upload_at_copy_peak_ms": frames[peak]["upload_ms"] if copies else 0,
        "pipeline_at_copy_peak_ms": round(profiles[peak]["Scene pipeline preparation"], 4) if copies else 0,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--details", action="store_true", help="one row per buffer")
    mode.add_argument("--blocks", action="store_true", help="only buffers requiring new device memory")
    parser.add_argument("logs", nargs="+", type=Path)
    options = parser.parse_args()
    rows = [r for path in options.logs for r in report(path, options.details or options.blocks)
            if not options.blocks or r["new_bytes"]]
    if rows:
        writer = csv.DictWriter(sys.stdout, rows[0], lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)

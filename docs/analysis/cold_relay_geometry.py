"""Reconcile the ColdRelay --repeat mesh plan with Vulkan buffer copies."""

import argparse
import csv
import sys
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path
from typing import NamedTuple

from cold_relay_vulkan import TRANSITION_COLUMNS, transition


class Mesh(NamedTuple):
    index: int
    generation: int
    buffer_version: int
    version: int
    vertex_bytes: int
    index_bytes: int
    sections: int

    @property
    def key(self):
        return self[:3]


@dataclass
class Draws:
    vbo: int
    ibo: int
    passes: Counter = field(default_factory=Counter)
    sections: set = field(default_factory=set)
    skinned: bool = False
    upload: str = ""


def geometry(path):
    """Keep the plan for each entry, even when the device cache is already warm."""
    plan = None
    pairs = {}
    usage = {}
    writes = {}
    queued = {}
    draws = {}
    transferred = transfers = uniforms = uniform_bytes = 0
    entry = frame = expected = 0
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("MESH_SET "):
            expected = int(line.split()[1])
            plan = {}
            selected = {}
            selection_count = None
            # The final key check repeats the plan. Preserve earlier menu uploads.
        elif line.startswith("MESH_BUFFER "):
            _, handle, flags, _ = line.split()
            usage[int(handle)] = int(flags)
        elif plan is None:
            # The initial menu builds its own fullscreen quad before Enter.
            continue
        elif line.startswith("MESH_PLAN "):
            parts = line.split(maxsplit=10)
            mesh = Mesh(*map(int, parts[1:8]))
            source = tuple(map(int, parts[8:10]))
            record = mesh, source, parts[10]
            if plan.setdefault(mesh.key, record) != record:
                raise ValueError(f"{path}: conflicting candidate {mesh.key}")
        elif line.startswith("MESH_SELECTION "):
            selection_count = int(line.split()[1])
        elif line.startswith("MESH_SELECTED "):
            index, generation, version, vertices, indices = map(int, line.split()[1:])
            key = index, generation, version
            if selection_count is None or key in selected:
                raise ValueError(f"{path}: unexpected selection {key}")
            selected[key] = vertices, indices
        elif line.startswith("MESH_WRITE "):
            handle, size, copied = map(int, line.split()[1:])
            if not copied and usage[handle] & 4:  # BufferUsage::Uniform, mapped by Vulkan.
                uniforms += 1
                uniform_bytes += size
                continue
            if handle in writes or size != copied:
                raise ValueError(f"{path}: partial or duplicate write for buffer {handle}")
            writes[handle] = size
        elif line.startswith("MESH_RANGE "):
            handle, offset, size, region = map(int, line.split()[1:])
            if not size or queued.get(handle, 0) != offset:
                raise ValueError(f"{path}: non-contiguous mesh range for {handle}")
            queued[handle] = offset + size
            transferred += size
            transfers += int(region == 0)
        elif line.startswith("MESH_USE "):
            parts = line.split(maxsplit=14)
            mesh = Mesh(*map(int, parts[1:8]))
            key = mesh.key
            vbo, ibo, section, bones = map(int, parts[8:12])
            render_pass = parts[13]
            if key not in plan or plan[key][0] != mesh:
                raise ValueError(f"{path}: unplanned or changed mesh {mesh}")
            if not vbo or not ibo or pairs.setdefault(key, (vbo, ibo)) != (vbo, ibo):
                raise ValueError(f"{path}: missing or replaced buffer pair {key}")
            item = draws.setdefault(key, Draws(vbo, ibo))
            if vbo in queued or ibo in queued:
                if (item.upload or queued.pop(vbo, None) != mesh.vertex_bytes or
                        queued.pop(ibo, None) != mesh.index_bytes or not usage[vbo] & 1 or not usage[ibo] & 2):
                    raise ValueError(f"{path}: incomplete or repeated queued pair for {key}")
                item.upload = "menu"
            if vbo in writes or ibo in writes:
                if (item.upload or writes.pop(vbo, None) != mesh.vertex_bytes or
                        writes.pop(ibo, None) != mesh.index_bytes or not usage[vbo] & 1 or not usage[ibo] & 2):
                    raise ValueError(f"{path}: incomplete or repeated upload for {key}")
                transferred += mesh.vertex_bytes + mesh.index_bytes
                transfers += 2
                item.upload = "menu" if section == -1 else render_pass
            if section >= 0:
                if section >= mesh.sections or render_pass == "-":
                    raise ValueError(f"{path}: unresolved section or pass for {key}")
                item.passes[render_pass] += 1
                item.sections.add(section)
                item.skinned |= bool(bones)
        elif line.startswith("TRANSFER "):
            # Independent counters at vkCmdCopyBuffer include non-mesh calls too.
            if writes or (transfers, transferred) != tuple(map(int, line.split()[3:])):
                raise ValueError(f"{path}: unattributed copy in {line}")
            transfers = transferred = 0
        elif line.startswith("MARK "):
            if "ColdRelay.scene" in line:
                frame += 1
                if frame == 1:
                    entry += 1
                    roots = {key[:2] for key, (_, source, _) in plan.items() if key[:2] == source}
                    if len(roots) != expected or any(source not in roots for _, source, _ in plan.values()):
                        raise ValueError(f"{path}: incomplete source set")
                    # The original #4375 logs predate collect_mesh_uploads.
                    if selection_count is not None:
                        large = {key: (m.vertex_bytes, m.index_bytes) for key, (m, _, _) in plan.items()
                                 if m.vertex_bytes + m.index_bytes >= 2 << 20}
                        if selection_count != len(selected) or selected != large:
                            raise ValueError(f"{path}: selection differs from the independent mesh plan")
                    yield entry, plan, draws, uniforms, uniform_bytes
                    initial = {k for k, item in draws.items() if item.passes}
                elif initial != set(draws) or any(item.upload for item in draws.values()):
                    raise ValueError(f"{path}: geometry changed after entry {entry}, frame {frame}")
                draws = {}
            elif frame:
                if frame != 20:
                    raise ValueError(f"{path}: entry {entry} had {frame} frames")
                frame = 0
            uniforms = uniform_bytes = 0
    if queued:
        raise ValueError(f"{path}: unused queued buffers {queued}")
    if entry != 2 or frame != 20:
        raise ValueError(f"{path}: expected two 20-frame entries")


def keys(path):
    for entry, plan, draws, _, _ in geometry(path):
        for key, (mesh, source, name) in sorted(plan.items()):
            item = draws.get(key, Draws(0, 0))
            yield dict(run=path.stem, entry=entry, **mesh._asdict(),
                       source_index=source[0], source_generation=source[1],
                       kind="source" if source == key[:2] else "uv",
                       sections_used=len(item.sections), skinned=int(item.skinned),
                       vbo=item.vbo, ibo=item.ibo, draws=sum(item.passes.values()),
                       passes=" ".join(f"{p}={n}" for p, n in sorted(item.passes.items())),
                       upload=item.upload, name=name)


def summary(path):
    for entry, plan, draws, uniforms, uniform_bytes in geometry(path):
        used = {k for k, item in draws.items() if item.passes}
        large = {k for k, (m, _, _) in plan.items() if m.vertex_bytes + m.index_bytes >= 2 << 20}
        uv = {k for k, (_, source, _) in plan.items() if source != k[:2]}
        copied = {k for k, item in draws.items() if item.upload}
        early = {k for k in copied if draws[k].upload == "menu"}

        def size(group, plan=plan):
            return sum(plan[k][0].vertex_bytes + plan[k][0].index_bytes for k in group)

        yield dict(run=path.stem, entry=entry, candidates=len(plan), planned_bytes=size(plan),
                   used=len(used), draws=sum(sum(item.passes.values()) for item in draws.values()),
                   used_bytes=size(used), originals=len(used - uv), original_bytes=size(used - uv),
                   variants=len(used & uv), variant_bytes=size(used & uv),
                   large=len(large), large_bytes=size(large), large_unused=size(large - used),
                   early_bytes=size(early), activation_bytes=size(copied - early),
                   uniform_writes=uniforms, uniform_bytes=uniform_bytes)


def timing(path):
    rows = [dict(zip(TRANSITION_COLUMNS, row, strict=True)) for row in transition(path)]
    start = next(i for i, row in enumerate(rows) if row["scene"] == "ColdRelay")
    menu = rows[:start]
    mission = rows[start:start + 20]
    if len(mission) != 20 or any(row["scene"] != "ColdRelay" for row in mission):
        raise ValueError(f"{path}: incomplete first entry")
    return dict(run=path.stem, enter_1_ms=rows[start]["returned_ms"], enter_20_ms=rows[start + 19]["returned_ms"],
                cpu_1_ms=rows[start]["cpu_ms"], menu_poll_max_ms=max(r["next_poll_ms"] for r in menu),
                menu_bytes=sum(r["buffer_bytes"] for r in menu), activation_bytes=rows[start]["buffer_bytes"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--keys", action="store_true", help="one row per planned version and entry")
    mode.add_argument("--timing", action="store_true", help="use untraced logs with adjacent .tree files")
    parser.add_argument("logs", nargs="+", type=Path)
    args = parser.parse_args()
    if args.timing:
        rows = [timing(path) for path in args.logs]
    else:
        report = keys if args.keys else summary
        rows = [row for path in args.logs for row in report(path)]
    writer = csv.DictWriter(sys.stdout, fieldnames=rows[0].keys(), lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)

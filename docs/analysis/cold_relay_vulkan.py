"""Summarize Linux cold_relay_frames.py --repeat captures with the Vulkan probe."""

import argparse
import ast
import csv
import subprocess
import sys
import time
from collections import Counter
from pathlib import Path
from typing import NamedTuple


def monitor(device, output, command):
    """Sample link state in a separate process, including while the Player blocks."""
    with output.open("w") as log, subprocess.Popen(command) as player:
        while player.poll() is None:
            print(time.monotonic(), (device / "current_link_speed").read_text().split()[0],
                  (device / "current_link_width").read_text().strip(), file=log)
            time.sleep(.005)
        if player.returncode:
            raise SystemExit(player.returncode)


def sections(path):
    frames = {}
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("F "):
            _, index, cpu, gpu = line.split()
            totals = Counter(cpu=float(cpu), gpu=float(gpu))
            frames[int(index)] = totals
        elif line.startswith("S "):
            _, parent, elapsed, children, count, label = line.split(maxsplit=5)
            totals[label] += float(elapsed)
            totals[label + " self"] += float(elapsed) - float(children)
    return frames


def texture_selection(path):
    """Compare the last automatic selection with cache use on each entry, including hits."""
    selected = {}
    used = {}
    expected = None
    in_mission = False
    entry = 0
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("SELECTION "):
            _, roots, count = line.split()
            expected = int(count)
            selected.clear()
        elif line.startswith(("SELECTED ", "USED ")):
            event, index, generation, version, size, name = line.split(maxsplit=5)
            key = int(index), int(generation), int(version)
            records = selected if event == "SELECTED" else used
            records[key] = int(size), name
        elif line.startswith("MARK "):
            frame = ast.literal_eval(line[5:])
            mission = frame["scene"].endswith("/ColdRelay.scene")
            if mission and not in_mission:
                entry += 1
                if expected != len(selected) or not used:
                    raise ValueError(f"{path}: missing selection or cache trace at frame {frame['i']}")
                for key in sorted(selected.keys() | used.keys()):
                    if key in selected and key in used and selected[key] != used[key]:
                        raise ValueError(f"{path}: inconsistent size or name for image {key}")
                    size, name = (selected[key] if key in selected else used[key])
                    yield [path.stem, entry, frame["i"], roots, *key, size, int(key in selected), int(key in used), name]
                expected = None
            in_mission = mission
            used.clear()
    if not entry:
        raise ValueError(f"{path}: no ColdRelay entry")


TRANSITION_COLUMNS = (
    "run frame scene returned_ms next_poll_ms link_GT_s_x_width cpu_ms gpu_ms present_ms "
    "shader_selection_ms texture_selection_ms poll_ms upload_ms pipeline_ms in_flight packets "
    "copies queued_bytes staging_capacity staging_bytes destination_bytes matched reuploaded "
    "texture_bytes buffer_bytes queued_mesh_bytes mesh_destination_bytes"
).split()


def transition(path):
    """Keep every frame from the Enter event through the end of the run."""
    profiles = sections(path.with_suffix(".tree"))
    # Integrated GPUs have no discrete PCIe link to sample.
    link = path.with_suffix(".link")
    readings = iter(link.read_text().splitlines() if link.exists() else ())
    sample = next(readings, "").split()
    if link.exists() and not sample:
        raise ValueError(f"{path}: missing PCIe samples")
    marks = []
    queue = (0,) * 9
    transfer = None
    enter = 5  # Four startup frames and the level selection page.
    traced = False
    selected, used, misses = set(), set(), set()
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("PRELOADED "):
            enter = int(line.split()[1])
        elif line.startswith("QUEUE "):
            queue = tuple(map(int, line.split()[1:]))
            if len(queue) == 7:  # Captures before the mesh queue.
                queue += (0, 0)
        elif line.startswith("TRANSFER "):
            transfer = tuple(map(int, line.split()[1:]))
        elif line.startswith("SELECTION "):
            traced = True
            selected.clear()
        elif line.startswith(("SELECTED ", "USED ", "MISS ")):
            event, index, generation, version, *_ = line.split()
            {"SELECTED": selected, "USED": used, "MISS": misses}[event].add((index, generation, version))
        elif line.startswith("MARK "):
            mark = ast.literal_eval(line[5:])
            if mark["i"] != len(marks) or transfer is None:
                raise ValueError(f"{path}: missing frame or transfer at {mark['i']}")
            hits = (len(selected & used), len(selected & misses)) if traced else ("", "")
            marks.append((mark, queue, transfer, *hits))
            transfer = None
            used.clear()
            misses.clear()
    if len(marks) <= enter:
        raise ValueError(f"{path}: missing Enter frame")
    start = marks[enter][0]["start"]
    previous = marks[enter - 1][1]
    for i, (mark, queue, transfer, matches, duplicates) in enumerate(marks[enter:], enter):
        profile = profiles[i]
        end = marks[i + 1][0]["post_poll"] if i + 1 < len(marks) else None
        speeds = {}
        while sample and float(sample[0]) < (end or mark["returned"]):
            if float(sample[0]) >= mark["post_poll"]:
                speeds[f"{sample[1]}x{sample[2]}"] = None
            sample = next(readings, "").split()
        packets, copies, size, mesh_size = (queue[j] - previous[j] for j in (1, 2, 3, 7))
        if not (0 <= packets <= 2 and 0 <= copies <= 32 and min(size, mesh_size) >= 0
                and size + mesh_size <= packets * (16 << 20)
                and 0 <= queue[0] <= 2 and queue[4] <= 32 << 20 and queue[5] <= 32 << 20):
            raise ValueError(f"{path}: upload budget exceeded in frame {i}")
        previous = queue
        durations = [profile[key] for key in ("cpu", "gpu", "Present", "Scene shader selection",
                     "Scene texture selection")]
        durations.extend((profile["Scene upload poll"] + profile["Scene texture poll"],
                          profile["Scene resource upload"] + profile["Scene texture upload"],
                          profile["Probe create pipeline"]))
        yield [path.stem, i, Path(mark["scene"]).stem, round(1000 * (mark["returned"] - start), 3),
               round(1000 * (end - mark["post_poll"]), 3) if end else "", "/".join(speeds),
               *(round(t, 4) for t in durations), queue[0], packets, copies, size, *queue[4:7],
               matches, duplicates, transfer[1], transfer[3], mesh_size, queue[8]]


def upload_summary(path, *, allocations=False):
    """First automatic transition. Measure the upload interval between SDL polls."""
    rows = [dict(zip(TRANSITION_COLUMNS, row, strict=True)) for row in transition(path)]
    first = next(i for i, row in enumerate(rows) if row["scene"] == "ColdRelay")
    menu = rows[:first]
    mission = rows[first:first + 20]
    if len(mission) != 20 or any(row["scene"] != "ColdRelay" for row in mission):
        raise ValueError(f"{path}: incomplete first entry")
    start = next(i for i, row in enumerate(menu) if row["upload_ms"])
    last = max(i for i, row in enumerate(menu) if row["packets"])
    done = next(i for i in range(last + 1, first + 1) if not rows[i]["in_flight"])
    shaders = next(i for i, row in enumerate(menu) if row["shader_selection_ms"])
    rss = next((line.split()[-1] for line in path.read_text(errors="replace").splitlines()
                if "Maximum resident set size (kbytes)" in line), "")
    result = {
        "run": path.stem,
        "enter_1_ms": mission[0]["returned_ms"],
        "enter_20_ms": mission[-1]["returned_ms"],
        "cpu_1_ms": mission[0]["cpu_ms"],
        "cpu_20_ms": mission[-1]["cpu_ms"],
        "menu_poll_max_ms": max(row["next_poll_ms"] for row in menu),
        "switch_poll_ms": mission[0]["next_poll_ms"],
        "upload_ticks": done - start,
        "upload_span_ms": round(sum(row["next_poll_ms"] for row in rows[start:done]), 3),
        "upload_cpu_ms": round(sum(row["upload_ms"] + row["poll_ms"] for row in rows[start:done + 1]), 3),
        "upload_peak_ms": max(row["upload_ms"] for row in menu),
        "early_packets": sum(row["packets"] for row in menu[:shaders]),
        "packets": sum(row["packets"] for row in menu),
        "double_ticks": sum(row["packets"] == 2 for row in menu),
        "queued_bytes": sum(row["queued_bytes"] for row in menu),
        "staging_peak_bytes": max(row["staging_bytes"] for row in menu),
        "destination_bytes": menu[-1]["destination_bytes"],
        "queued_mesh_bytes": sum(row["queued_mesh_bytes"] for row in menu),
        "mesh_destination_bytes": menu[-1]["mesh_destination_bytes"],
        "activation_buffer_bytes": mission[0]["buffer_bytes"],
        "mesh_ticks": sum(bool(row["queued_mesh_bytes"]) for row in menu),
        "rss_peak_kib": rss,
    }
    if allocations:
        result.update(allocation_summary(path, menu))
    return result


class ImageAllocation(NamedTuple):
    size: int
    blocks: int
    allocated: int
    begin: float
    create: float
    vma: float
    driver: float
    name: str


def allocation_summary(path, menu):
    """Attribute upload costs to nested calls and count live VMA blocks across the entire run."""
    live = peak = blocks = peak_blocks = 0
    preferred = None
    images = []
    image_frames = set()
    frame = 0
    first_packet = next(row["frame"] for row in menu if row["packets"])
    menu_frames = {row["frame"]: row for row in menu}
    # Buffer creation can spend the whole tick before a single copy is recorded.
    mesh_frames = set()
    mesh_bytes = 0
    for row in menu:
        if row["queued_mesh_bytes"] or row["mesh_destination_bytes"] > mesh_bytes:
            mesh_frames.add(row["frame"])
        mesh_bytes = row["mesh_destination_bytes"]
    block_max_ms = 0
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("ALLOC_DEVICE "):
            preferred = int(line.split()[3])
        elif line.startswith("ALLOC_BLOCK "):
            _, size, _, duration, image, status = line.split()
            if int(status) == 0:
                if frame in mesh_frames and not int(image):
                    block_max_ms = max(block_max_ms, float(duration))
                live += int(size)
                blocks += 1
                peak = max(peak, live)
                peak_blocks = max(peak_blocks, blocks)
        elif line.startswith("FREE_BLOCK "):
            live -= int(line.split()[1])
            blocks -= 1
            if live < 0 or blocks < 0:
                raise ValueError(f"{path}: unmatched device memory release")
        elif line.startswith("MARK "):
            frame += 1
        elif line.startswith("ALLOC_IMAGE ") and frame in menu_frames:
            _, _, _, size, count, allocated, begin, create, vma, driver, name = line.split(maxsplit=10)
            if int(size):
                image_frames.add(frame)
                images.append(ImageAllocation(int(size), int(count), int(allocated), float(begin),
                                              float(create), float(vma), float(driver), name))
    if preferred is None or not images or blocks or live:
        raise ValueError(f"{path}: missing allocation trace or unbalanced memory events")
    if sum(image.size for image in images) != menu[-1]["destination_bytes"]:
        raise ValueError(f"{path}: incomplete destination image trace")
    slowest = max(images, key=lambda image: image.begin)
    return {
        "preferred_bytes": preferred,
        "block_peak_bytes": peak,
        "blocks_peak_count": peak_blocks,
        "image_ticks": len(image_frames),
        "ticks_before_packet": first_packet - min(image_frames),
        "image_poll_max_ms": max(menu_frames[i]["next_poll_ms"] for i in image_frames),
        "mesh_poll_max_ms": max((menu_frames[i]["next_poll_ms"] for i in mesh_frames), default=0),
        "non_image_block_max_on_mesh_ticks_ms": block_max_ms,
        "first_packet_poll_ms": menu_frames[first_packet]["next_poll_ms"],
        "images": len(images),
        "new_blocks": sum(image.blocks for image in images),
        "new_bytes": sum(image.allocated for image in images),
        "begin_ms": round(sum(image.begin for image in images), 4),
        "create_ms": round(sum(image.create for image in images), 4),
        "vma_ms": round(sum(image.vma for image in images), 4),
        "allocate_ms": round(sum(image.driver for image in images), 4),
        "slowest_image": slowest.name,
        "begin_max_ms": slowest.begin,
        "allocate_at_max_ms": slowest.driver,
    }


def samples(path):
    frames = sections(path.with_suffix(".tree"))
    link = path.with_suffix(".link")
    readings = [line.split() for line in link.read_text().splitlines()] if link.exists() else []
    transfer = None
    entry = 0
    mission_frame = 0
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("TRANSFER "):
            transfer = list(map(int, line.split()[1:]))
        if not line.startswith("MARK "):
            continue
        frame = ast.literal_eval(line[5:])
        if transfer is None:
            raise ValueError(f"{path}: missing TRANSFER before frame {frame['i']}")
        uploads, textures, copies, buffers = transfer
        transfer = None
        if not frame["scene"].endswith("/ColdRelay.scene"):
            mission_frame = 0
            continue
        if not mission_frame:
            entry += 1
        mission_frame += 1
        if mission_frame not in (1, 2, 3, 5, 20):
            continue
        speeds = dict.fromkeys(f"{speed}x{width}" for t, speed, width in readings
                               if frame["present"] <= float(t) <= frame["returned"])
        s = frames[frame["i"]]
        if not s["Probe present"]:
            raise ValueError(f"{path}: missing present probe in frame {frame['i']}")
        times = [s[key] for key in (
            "cpu", "SceneManager Render", "Present", "Probe queue idle", "Probe present", "gpu",
            "Probe drain pending destroy", "Probe read loaded texture", "Probe submesh bounds",
            "Probe parse shader text", "Probe sky visibility self", "Probe lightmap self",
            "Probe create texture", "Probe create buffer", "Probe create pipeline",
            "Probe upload texture", "Probe upload buffer", "Vulkan frame slot wait (wall)",
            "Vulkan acquire image (wall)", "Vulkan compose recording (wall)", "Vulkan queue submit (wall)",
        )]
        yield [path.stem, entry, mission_frame, frame["i"], "/".join(speeds),
               uploads, textures, copies, buffers, *(round(t, 4) for t in times)]
    if entry != 2:
        raise ValueError(f"{path}: expected two mission entries, got {entry}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--monitor", nargs=2, metavar=("PCI_DEVICE_DIR", "OUTPUT"), type=Path)
    report = parser.add_mutually_exclusive_group()
    report.add_argument("--selection", action="store_true", help="compare PROBE_TEXTURE_SELECTION records")
    report.add_argument("--transition", action="store_true", help="full transition CSV with upload and PCIe data")
    report.add_argument("--upload-summary", action="store_true", help="summarize queued uploads on first entry")
    report.add_argument("--allocations", action="store_true", help="summarize PROBE_IMAGE_ALLOCATIONS records")
    parser.add_argument("args", nargs="+", help="Player command after --, or probe logs")
    options = parser.parse_args()
    if options.monitor:
        monitor(*options.monitor, options.args)
    elif options.upload_summary or options.allocations:
        results = [upload_summary(Path(log), allocations=options.allocations) for log in options.args]
        writer = csv.DictWriter(sys.stdout, fieldnames=results[0].keys(), lineterminator="\n")
        writer.writeheader()
        writer.writerows(results)
    elif options.transition:
        writer = csv.writer(sys.stdout, lineterminator="\n")
        writer.writerow(TRANSITION_COLUMNS)
        for log in options.args:
            writer.writerows(transition(Path(log)))
    elif options.selection:
        writer = csv.writer(sys.stdout, lineterminator="\n")
        writer.writerow("run entry frame roots index generation version bytes selected used name".split())
        for log in options.args:
            writer.writerows(texture_selection(Path(log)))
    else:
        writer = csv.writer(sys.stdout, lineterminator="\n")
        writer.writerow("run entry frame index link_GT_s_x_width uploads texture_bytes copies buffer_bytes "
                        "cpu_ms render_ms present_ms idle_ms present_call_ms gpu_ms destroy_ms read_ms "
                        "bounds_ms parse_ms sky_self_ms lightmap_self_ms create_texture_ms create_buffer_ms "
                        "pipeline_ms upload_texture_ms upload_buffer_ms slot_ms acquire_ms compose_ms submit_ms".split())
        for log in options.args:
            writer.writerows(samples(Path(log)))

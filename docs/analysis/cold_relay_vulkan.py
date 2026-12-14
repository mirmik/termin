"""Summarize Linux cold_relay_frames.py --repeat captures with the Vulkan probe."""

import argparse
import ast
import csv
import subprocess
import sys
import time
from collections import Counter
from pathlib import Path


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
    parser.add_argument("--selection", action="store_true", help="compare PROBE_TEXTURE_SELECTION records")
    parser.add_argument("args", nargs="+", help="Player command after --, or probe logs")
    options = parser.parse_args()
    if options.monitor:
        monitor(*options.monitor, options.args)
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

"""Join Linux Player pipeline descriptors and native profiler calls across runs."""

import ast
import csv
import hashlib
import sys
from collections import Counter
from pathlib import Path


def timings(path):
    # The probe uses a distinct PSO section for each call. Normal fixed-name
    # profiling merges all creations under the same draw parent.
    sections = []
    calls = {}
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("F "):
            _, frame, cpu, _ = line.split()
            sections.clear()
            calls.clear()
        elif line.startswith("S "):
            _, parent, elapsed, _, count, name = line.split(maxsplit=5)
            sections.append((int(parent), float(elapsed), name))
            if not name.startswith("vkCreate") or int(parent) < 0:
                continue
            ancestor, outer, label = sections[int(parent)]
            if not label.startswith("PSO "):
                if name == "vkCreateGraphicsPipelines":
                    raise ValueError(f"{path}: unexpected parent {label}")
                continue
            costs = calls.setdefault(label, Counter())
            costs[name] += float(elapsed)
            if name != "vkCreateGraphicsPipelines":
                continue
            if count != "1":
                raise ValueError(f"{path}: unexpected parent {label} or count {count}")
            chain = []
            while ancestor >= 0:
                ancestor, _, scope = sections[ancestor]
                if scope == "Execute Passes":
                    break
                chain.append(scope)
            yield int(frame), cpu, int(label.split()[1]), chain[-1], outer, costs


def pipeline_lines(path):
    # A worker's long shaderc command on stderr can surround one complete
    # Python frame marker on stdout when both streams share a log.
    for line in path.read_text(errors="replace").splitlines():
        if line.startswith("SHADER ") and "MARK {'i': " in line:
            start = line.index("MARK {'i': ")
            yield line[:start]  # Thread IDs and timestamps precede the command.
            line = line[start:]
        yield line


def rows(path):
    descriptors = {}
    ready = set()
    mission = {}
    entry = ordinal = 0
    for line in pipeline_lines(path):
        if line.startswith("PREPARED\t"):
            ready.add(line.split("\t")[1])
        elif line.startswith("PIPELINE\t"):
            _, serial, pid, tid, *desc, version = line.split("\t")
            if pid != tid or len(desc) != 10:
                raise ValueError(f"{path}: unexpected thread or descriptor for {serial}")
            # Exclude debug names and local handles. Stage entry points and
            # fingerprints of actual vkCreateShaderModule inputs replace them.
            stages = [stage.rsplit(":", 1)[-1] for stage in desc[:3]]
            key = hashlib.sha256("\t".join(stages + desc[3:]).encode()).hexdigest()[:16]
            descriptors[int(serial)] = (key, version, int(version in ready), *desc)
        elif line.startswith("MARK "):
            mark = ast.literal_eval(line[5:])
            if mark["scene"].endswith("/ColdRelay.scene"):
                if not ordinal:
                    entry += 1
                ordinal += 1
                mission[mark["i"]] = entry, ordinal
            else:
                ordinal = 0
    if entry != 2:
        raise ValueError(f"{path}: expected two mission entries, got {entry}")
    for frame, cpu, serial, name, outer, costs in timings(path.with_suffix(".tree")):
        if frame in mission:
            yield [path.stem, *mission[frame], frame, cpu, serial, name, outer,
                   costs["vkCreateGraphicsPipelines"], costs["vkCreatePipelineLayout"],
                   costs["vkCreateDescriptorSetLayout"], costs["vkCreateRenderPass"],
                   round(outer - sum(costs.values()), 6), *descriptors[serial]]


if __name__ == "__main__":
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow("run entry ordinal frame cpu_ms serial pass create_ms vulkan_ms layout_ms descriptor_ms "
                    "render_pass_ms other_ms key version prepared "
                    "vertex fragment geometry layouts topology raster depth blend mask targets".split())
    for arg in sys.argv[1:]:
        writer.writerows(rows(Path(arg)))

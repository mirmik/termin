"""Check --repeat pipeline captures against #4378 or a control from the same build."""

import argparse
import ast
import csv
import hashlib
import sys
from pathlib import Path

from cold_relay_pipelines import rows
from cold_relay_vulkan import sections


def summarize(log, reference, *, all_passes=False, extra_keys=(), control=False):
    marks, workers, plans, used = [], [], {}, set()
    asynchronous = set()
    first = []
    profiles = sections(log.with_suffix(".tree"))
    for line in log.read_text(errors="replace").splitlines():
        if line.startswith("MARK "):
            mark = ast.literal_eval(line[5:])
            if mark["i"] != len(marks):
                raise ValueError(f"{log}: missing frame")
            marks.append(mark)
            if mark["scene"].endswith("/ColdRelay.scene"):
                first.append(mark["i"])
        elif line.startswith("ASYNC\t"):
            _, *desc, version = line.split("\t")
            stages = [stage.rsplit(":", 1)[-1] for stage in desc[:3]]
            key = hashlib.sha256("\t".join(stages + desc[3:]).encode()).hexdigest()[:16]
            asynchronous.add((key, version))
        elif line.startswith("WORKER\t"):
            _, tid, elapsed, result = line.split("\t")
            if result != "0" or first:
                raise ValueError(f"{log}: failed or late background creation on {tid}")
            workers.append(float(elapsed))
        elif len(first) < 20 and line.startswith("PLAN\t"):
            _, serial, key_hash = line.split("\t")
            plans[serial] = key_hash
        elif line.startswith("USED\t"):
            _, serial, key_hash = line.split("\t")
            # Snow can appear on the second visit when entering the mission
            # quickly. Count only lookups of the original set of plans.
            if len(first) >= 20 and (not all_passes or serial not in plans):
                continue
            if not first and not marks:
                raise ValueError(f"{log}: lookup before menu")
            if plans.get(serial) != key_hash:
                raise ValueError(f"{log}: inconsistent lookup {serial}")
            used.add(serial)

    if len(first) != 40 or first[19] - first[0] != 19 or first[39] - first[20] != 19:
        raise ValueError(f"{log}: expected two visits of 20 frames")
    entry = first[0]
    enter = 5  # Four startup frames and the level selection page.
    sync = list(rows(log))
    colors = [r for r in sync if r[6] == "Color"]
    relevant = sync if all_passes else colors
    extra = asynchronous - reference
    if plans and (reference - asynchronous or {k for k, _ in extra} != set(extra_keys) or
                  len(extra) != len(extra_keys) or
                  len(workers) != len(asynchronous) or len(plans) != len(asynchronous) or
                  len(used) < len(reference) or relevant):
        raise ValueError(f"{log}: missing {reference - asynchronous}, extra {extra}, "
                         f"unused {plans.keys() - used}, synchronous {len(relevant)}")
    if not plans and (not control or asynchronous or workers or len(relevant) != len(reference) or
                      {(r[13], r[14]) for r in relevant} != reference):
        raise ValueError(f"{log}: incomplete control run")

    def interval(start, stop):
        return 1000 * max(marks[i + 1]["post_poll"] - marks[i]["post_poll"] for i in range(start, stop))

    def peak(scope):
        return max(profiles[i][scope] for i in range(enter, entry))

    yield log.stem, len(plans), len(used), len(colors), len(sync), *(
        round(t, 3) for t in (
            sum(workers), sum(r[8] for r in sync), peak("Scene shader selection"),
            peak("Scene pipeline resolution"), peak("Scene pipeline preparation"),
            interval(enter, entry), interval(entry, first[19] + 1),
            profiles[entry]["cpu"], profiles[entry + 1]["cpu"],
            1000 * (marks[first[19]]["returned"] - marks[enter]["start"]),
            profiles[first[20]]["cpu"],
        )
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--control-log", type=Path, help="--repeat log with PROBE_SKIP_PIPELINE_PREPARATION=1")
    scope = parser.add_mutually_exclusive_group()
    scope.add_argument("--all-passes", action="store_true", help="check the full two-visit control, including postprocessing")
    scope.add_argument("--color-only", action="store_true", help="check the Color subset of the two-visit control")
    parser.add_argument("--extra-key", action="append", default=[], help="expected additional authored pipeline fingerprint")
    parser.add_argument("logs", nargs="+", type=Path)
    args = parser.parse_args()
    if args.all_passes or args.color_only:
        if not args.control_log:
            parser.error("two-visit comparison requires --control-log")
        control = [r for r in rows(args.control_log) if args.all_passes or r[6] == "Color"]
        expected = {(r[13], r[14]) for r in control}
        if len(control) != len(expected) or not expected:
            parser.error("empty control or repeated pipeline creation")
    elif args.extra_key:
        parser.error("--extra-key requires --all-passes or --color-only")
    elif args.control_log:
        colors = [r for r in rows(args.control_log) if r[6] == "Color"]
        expected = {(r[13], r[14]) for r in colors if r[1] == 1}
        if len(colors) != len(expected):
            parser.error(f"{args.control_log}: duplicate or repeated Color creation")
    else:
        with Path(__file__).with_name("cold_relay_pipelines.csv").open() as source:
            expected = {(r["key"], r["version"]) for r in csv.DictReader(source)
                        if r["run"] == "clean" and r["entry"] == "1" and r["pass"] == "Color"}
    if not args.all_passes and not args.color_only and len(expected) != 9:
        parser.error(f"expected 9 Color keys in the reference, found {len(expected)}")
    out = csv.writer(sys.stdout, lineterminator="\n")
    out.writerow("run planned used color_misses sync_calls worker_ms sync_vk_ms selection_ms "
                 "resolution_ms preparation_ms menu_sdl_ms mission_sdl_ms first_ms second_ms "
                 "to_20_ms repeat_ms".split())
    for log in args.logs:
        out.writerows(summarize(log, expected, all_passes=args.all_passes, extra_keys=args.extra_key,
                                control=log == args.control_log or not (args.all_passes or args.color_only)))

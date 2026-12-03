"""Compare rigid forecast rows with a variable-length material step after first touch."""

import argparse
import ctypes as ct
import json
import math
import statistics
import tempfile
import xml.etree.ElementTree as ET
from contextlib import contextmanager, ExitStack
from pathlib import Path
from time import perf_counter_ns
from types import SimpleNamespace

import mujoco as mj
import numpy as np

from predict_contact_cases import (
    A, B, DT, GRAVITY, LEDGE_X, LEDGE_Z, RADIUS, START_ANGLE, STEP_ANGLE,
    Predictor, rectangle_separation, scene,
)
from predict_contact_spider import time_run
from spider_contact_metrics import summarize
from spider_mujoco_contacts import contact_forces, record
from spider_termin_dynamics_mj import Bridge, geometry, run


MODES = {"control": DT, "rigid_rows": DT, "material_split": DT, "fine_12_5us": 12.5e-6, "fine_6_25us": 6.25e-6}
MAX_SPLITS = 4


class ContactForce(ct.Structure):
    _fields_ = [("geom1", ct.c_int), ("geom2", ct.c_int), ("world", ct.c_double * 3)]


class Phase(ct.Structure):
    _fields_ = [("start", ct.c_double), ("duration", ct.c_double), ("first_force", ct.c_int),
                ("force_count", ct.c_int), ("grouped_hits", ct.c_int)]


class Experiment(Predictor):
    def __init__(self, path):
        super().__init__(path)
        ptr = ct.c_void_p
        self.lib.compliant_contact_create.argtypes = [ptr, ct.c_int]
        self.lib.compliant_contact_create.restype = ptr
        self.lib.compliant_contact_destroy.argtypes = [ptr]
        self.lib.compliant_contact_destroy.restype = None
        self.lib.compliant_contact_step.argtypes = [ptr, ptr]
        self.lib.compliant_contact_step.restype = ct.c_int
        self.lib.spider_dynamics_enable_compliant.argtypes = [ptr, ct.c_int]
        self.lib.spider_dynamics_enable_compliant.restype = ptr
        self.lib.compliant_contact_trace.argtypes = [ptr, ct.POINTER(ct.POINTER(Phase)),
                                                      ct.POINTER(ct.POINTER(ContactForce)),
                                                      ct.POINTER(ct.POINTER(ct.c_double)), ct.POINTER(ct.c_int)]
        self.lib.compliant_contact_trace.restype = ct.c_int

    def trace(self, work, model, start):
        phases, forces, poses, exhausted = ct.POINTER(Phase)(), ct.POINTER(ContactForce)(), ct.POINTER(ct.c_double)(), ct.c_int()
        count = self.lib.compliant_contact_trace(work, ct.byref(phases), ct.byref(forces), ct.byref(poses), ct.byref(exhausted))
        intervals, boundaries, points = [], [], []
        for i in range(count):
            phase = phases[i]
            contacts = [
                (force.geom1, force.geom2, np.array(force.world))
                for force in forces[phase.first_force:phase.first_force + phase.force_count]
            ]
            intervals.append((phase.start, phase.duration, contacts))
            points.append(np.array(poses[i * model.nq:(i + 1) * model.nq]))
            if phase.grouped_hits:
                boundaries.append((phase.start + phase.duration, phase.grouped_hits))
        h = model.opt.timestep
        if (not 1 <= count <= MAX_SPLITS + 1 or len(boundaries) != count - 1
                or not math.isclose(sum(row[1] for row in intervals), h, abs_tol=1e-14, rel_tol=0.)
                or not math.isclose(intervals[0][0], start, abs_tol=1e-14, rel_tol=0.)
                or any(row[1] <= 0 for row in intervals)):
            raise AssertionError(f"Invalid split accounting at t={start}: {intervals}")
        return intervals, boundaries, points, bool(exhausted.value)

    def enable_spider(self, work, trace):
        result = self.lib.spider_dynamics_enable_compliant(work, trace)
        if not result:
            raise RuntimeError("Cannot initialize the compliant spider step")
        return result

    @contextmanager
    def stepper(self, model, mode, trace):
        if mode == "material_split":
            work = self.lib.compliant_contact_create(model._address, trace)
            call, destroy = self.lib.compliant_contact_step, self.lib.compliant_contact_destroy
        elif mode == "rigid_rows":
            work = self.lib.predict_contact_create(model._address)
            call, destroy = self.lib.predict_contact_step, self.lib.predict_contact_destroy
        else:
            yield lambda data: mj.mj_step(model, data), None
            return
        if not work:
            raise RuntimeError(f"Cannot initialize {mode}")
        try:
            def advance(data):
                if call(work, data._address):
                    raise RuntimeError(f"{mode} failed at t={data.time}s")

            yield advance, work
        finally:
            destroy(work)


def sphere(phase, *, stiff=False):
    height = GRAVITY * DT**2 * 100 * 101 / 2 + phase * GRAVITY * 101 * DT**2
    model = scene(f"""
        <geom type="plane" size="1 1 .05"/>
        <body pos="0 0 {RADIUS + height:.17g}"><freejoint/>
          <geom type="sphere" size="{RADIUS}" mass="1"/>
        </body>""", GRAVITY)
    if stiff:
        # Direct-format material keeps the same coefficients even at the 1 ms step.
        model.geom_solref[:] = (-4e6, -4e3)
    return model, mj.MjData(model), lambda q: q[2] - RADIUS, .25, 2


def box(offset):
    x = math.hypot(A, B) + offset + LEDGE_X
    z = .002 - LEDGE_Z
    model = scene(f"""
        <geom type="box" pos="{x} 0 {z}" size="{LEDGE_X} .015 {LEDGE_Z}"/>
        <body><joint type="slide" axis="1 0 0"/><joint type="slide" axis="0 0 1"/>
          <joint type="hinge" axis="0 1 0"/>
          <geom type="box" size="{A} .01 {B}" mass="1"/>
        </body>""", 0.)
    data = mj.MjData(model)
    data.qpos[2], data.qvel[2] = START_ANGLE, STEP_ANGLE / DT
    return model, data, lambda q: rectangle_separation(q[2], x - q[0], z - q[1]), .008, 2


def force_summary(history, stop):
    start, duration, force = history.T
    width = np.clip(stop - start, 0., duration)
    active = np.flatnonzero((force > 1e-5) & (width > 0))
    return dict(first_force_ms=1000 * start[active[0]] if len(active) else None,
                peak_force_N=force[width > 0].max(initial=0.), impulse_Ns=width @ force)


def force_error(history, reference, window, *, align):
    """Integrate absolute difference of the two piecewise-constant force histories."""
    series = []
    for curve in (history, reference):
        start, duration, force = curve.T
        active = np.flatnonzero(force > 1e-5)
        if align and not len(active):
            return None
        series.append((start - (start[active[0]] if align else 0.), duration, force))
    edges = np.unique(np.concatenate([window, *(t for t, _, _ in series)]))
    edges = edges[(edges >= window[0]) & (edges <= window[1])]
    mids = (edges[:-1] + edges[1:]) / 2
    values = []
    for start, duration, force in series:
        index = (np.searchsorted(start, mids, side="right") - 1).clip(0, len(start) - 1)
        values.append(np.where((mids >= start[index]) & (mids < start[index] + duration[index]), force[index], 0.))
    return float(np.abs(values[0] - values[1]) @ np.diff(edges))


def primitive(experiment, make, mode):
    model, data, gap, duration, vertical_index = make()
    h = MODES[mode]
    model.opt.timestep = h
    mj.mj_forward(model, data)
    history, events, velocity = [], [], []
    outer_gap, inner_gap, swept_gap = gap(data.qpos), gap(data.qpos), gap(data.qpos)
    capped = 0
    box_case = model.nq == 3
    with experiment.stepper(model, mode, trace=True) as (advance, work):
        for _ in range(round(duration / h)):
            t, old = data.time, data.qpos.copy()
            advance(data)
            if mode == "material_split":
                phases, hits, poses, exhausted = experiment.trace(work, model, t)
                events.extend(hits)
                capped += exhausted
            else:
                phases = [(t, h, contact_forces(model, data))]
                poses = [data.qpos]
            for start, width, contacts in phases:
                force = np.zeros(3)
                for g1, g2, world in contacts:
                    if {g1, g2} == {0, 1}:
                        force += world if g2 == 1 else -world
                history.append((start, width, *force))
            for pose in poses:
                inner_gap = min(inner_gap, gap(pose))
                if box_case:
                    # The planar slide/hinge coordinates linearly interpolate each Euler phase.
                    swept_gap = min(swept_gap, *(gap(old + f * (pose - old)) for f in np.linspace(0, 1, 33)))
                old = pose
            outer_gap = min(outer_gap, gap(data.qpos))
            velocity.append((data.time, data.qvel[vertical_index]))
    assert model.opt.timestep == h
    if np.any(data.warning.number) or not np.isfinite(data.qpos).all():
        raise RuntimeError(f"Invalid primitive trajectory for {mode}")
    trace = np.asarray(history, dtype=float)
    curve = np.column_stack((trace[:, :2], np.linalg.norm(trace[:, 2:], axis=1)))
    motion = np.array(velocity)
    rebound = motion[(motion[:, 0] > .1) & (motion[:, 1] > 0), 1] if not box_case else []
    result = force_summary(curve, duration)
    onset = result["first_force_ms"]
    if onset is not None:
        result["first_2ms_impulse_Ns"] = force_summary(curve, onset / 1000 + .002)["impulse_Ns"]
    result.update(vertical_impulse_Ns=float(trace[:, 1] @ trace[:, 4]),
                  outer_overlap_mm=-1000 * min(outer_gap, 0.), inner_overlap_mm=-1000 * min(inner_gap, 0.),
                  swept_overlap_mm=-1000 * min(swept_gap, 0.) if box_case else None,
                  peak_up_speed_m_s=max(rebound, default=0.) if not box_case else None,
                  final_angular_speed_rad_s=float(data.qvel[2]) if box_case else None,
                  final_outward_speed_m_s=float(-data.qvel[0]) if box_case else None,
                  splits=events, capped_steps=capped)
    return result, curve, trace


def sequence(experiment, phases):
    plane = '<geom type="plane" size="1 1 .05" contype="1" conaffinity="2"/>'
    bodies = "".join(f'<body pos="{i * .06} 0 {.025 + phase*DT}"><freejoint/>'
                     '<geom type="sphere" size=".025" mass="1" contype="2" conaffinity="1"/></body>'
                     for i, phase in enumerate(phases))
    model = scene(plane + bodies, 0.)
    data = mj.MjData(model)
    data.qvel[2::6] = -1.
    mj.mj_forward(model, data)
    with experiment.stepper(model, "material_split", trace=True) as (advance, work):
        advance(data)
        intervals, boundaries, _, capped = experiment.trace(work, model, 0.)
    onsets = {}
    for t, _, forces in intervals:
        for g1, g2, force in forces:
            if np.linalg.norm(force) > 1e-5:
                onsets.setdefault(max(g1, g2), t)
    expected = sorted(set(phases))[:MAX_SPLITS]
    np.testing.assert_allclose([t / DT for t, _ in boundaries], expected, atol=.0002, rtol=0.)
    assert [n for _, n in boundaries] == [phases.count(f) for f in expected]
    assert capped == (len(set(phases)) > MAX_SPLITS)
    assert data.time == model.opt.timestep == DT and not np.any(data.warning.number)
    assert set(onsets) == {i for i, phase in enumerate(phases, start=1) if phase in expected}
    for i, phase in enumerate(phases, start=1):
        if phase in expected:
            np.testing.assert_allclose(onsets[i] / DT, phase, atol=.0002, rtol=0.)
    return dict(splits=boundaries, load_onsets_s=onsets, exhausted=capped,
                accepted_phases=len(intervals), final_time_s=data.time)


def time_primitive(experiment, make, mode):
    samples = []
    for _ in range(21):
        model, data, _, duration, _ = make()
        mj.mj_forward(model, data)
        with experiment.stepper(model, mode, trace=False) as (advance, _):
            start = perf_counter_ns()
            for _ in range(round(duration / DT)):
                advance(data)
            samples.append((perf_counter_ns() - start) / (1000 * round(duration / DT)))
    return statistics.median(samples)


def primitive_study(experiment, output):
    results = {}
    cases = {f"ball_{p:.2f}": lambda p=p: sphere(p) for p in (.1, .45, .9)}
    cases.update(ball_stiff=lambda: sphere(.45, stiff=True), edge_hit=lambda: box(-.0001), edge_miss=lambda: box(.0001))
    for name, make in cases.items():
        results[name] = {}
        curves = {}
        for mode in MODES:
            metrics, curve, vector = primitive(experiment, make, mode)
            results[name][mode] = metrics
            curves[mode] = curve
            np.savez_compressed(output / f"{name}-{mode}.npz", force_history=curve, force_vector=vector)
        for mode, curve in curves.items():
            window = (.095, .145) if name.startswith("ball") else (0., .008)
            results[name][mode]["absolute_force_error_Ns"] = force_error(curve, curves["fine_6_25us"], window, align=False)
            results[name][mode]["aligned_force_error_Ns"] = force_error(curve, curves["fine_6_25us"],
                                                                       (0., .007 if name.startswith("edge") else .04), align=True)
        if name == "edge_miss":
            for item in results[name].values():
                assert item["first_force_ms"] is None and not item["splits"]
        results[name]["time_us_per_step"] = {mode: time_primitive(experiment, make, mode) for mode in tuple(MODES)[:3]}
    results["contact_groups"] = {"simultaneous": sequence(experiment, [.25, .25]),
                                 "sequential": sequence(experiment, [.25, .65]),
                                 "bounded": sequence(experiment, [.12, .23, .34, .45, .56, .67])}
    return results


def spider_record(experiment, bridge, path, case, mode, *, duration):
    with ExitStack() as stack:
        work, split = None, None
        stats = {"split_phases": 0, "capped_steps": 0, "max_grouped_hits": 0, "first_split_ms": None}
        h = MODES[mode]

        def step(model, data):
            nonlocal work, split
            t = data.time
            if work is None:
                work = stack.enter_context(bridge.workspace(model, predict=mode == "rigid_rows"))
                if mode == "material_split":
                    split = experiment.enable_spider(work, trace=True)
            if bridge.lib.spider_dynamics_step(work, data._address, 1):
                raise RuntimeError(f"Spider {mode}/{case} failed at t={t}s")
            if split is not None:
                phases, hits, _, exhausted = experiment.trace(split, model, t)
                stats["split_phases"] += len(hits)
                stats["capped_steps"] += exhausted
                if hits:
                    if stats["first_split_ms"] is None:
                        stats["first_split_ms"] = 1000 * hits[0][0]
                    stats["max_grouped_hits"] = max(stats["max_grouped_hits"], *(n for _, n in hits))
                return phases
            return None

        settings = SimpleNamespace(DURATION=duration, FEET=run.FEET, HIP=run.HIP, command=run.command)
        data = record(settings, path, case, h, contact_time_constant=.002, step=step, record_force_history=True)
        mass, bias = ct.c_double(), ct.c_double()
        bridge.lib.spider_dynamics_errors(work, ct.byref(mass), ct.byref(bias))
        if max(mass.value, bias.value) >= 1e-8 or np.any(data["other_ground_force"]):
            raise RuntimeError(f"Hybrid dynamics or ground geometry differ: {mass.value=}, {bias.value=}")
    return data, stats


def spider_metrics(trace, duration):
    curve = trace["force_history"]
    result = force_summary(curve, min(duration, .15))
    first = np.flatnonzero(trace["normal_force"].sum(axis=1) > 1e-5)[0]
    gaps = trace["contact_gap"].min(axis=1)
    after = np.arange(len(gaps)) >= first
    unloaded = trace["normal_force"].sum(axis=1) < 1e-5
    travel = trace["feet"][after, :, :2] - trace["feet"][first - 1, :, :2]
    result.update(peak_overlap_mm=-1000 * gaps[trace["t"] <= .15].min(),
                  unsupported_rebound_mm=1000 * gaps[after & unloaded & (trace["t"] <= .25)].max(initial=0.),
                  foot_drift_to_1s_mm=1000 * np.linalg.norm(travel[trace["t"][after] <= 1.], axis=2).max())
    if duration >= 4:
        result.update(summarize(trace))
    return result


def spider_study(experiment, bridge, output):
    results = {}
    for name, offset in (("low", -.0004), ("nominal", 0.), ("high", .0004)):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "spider.xml"
            tree = ET.parse(run.MODEL)
            root = tree.find("./worldbody/body[freejoint]")
            position = np.fromstring(root.attrib["pos"], sep=" ")
            position[2] += offset
            root.set("pos", " ".join(map(str, position)))
            tree.write(path, encoding="utf-8")
            cases = ["hold", "sweep", "slide", "plus", "minus"] if name == "nominal" else ["hold"]
            for case in cases:
                key = f"spider-{name}-{case}"
                results[key] = {}
                curves = {}
                for mode in MODES if case == "hold" else tuple(MODES)[:3]:
                    duration = .15 if mode.startswith("fine_") else 4.
                    trace, stats = spider_record(experiment, bridge, path, case, mode, duration=duration)
                    metrics = spider_metrics(trace, duration)
                    metrics.update(stats)
                    np.savez_compressed(output / f"{key}-{mode}.npz", **trace)
                    results[key][mode] = metrics
                    curves[mode] = trace["force_history"]
                    print(key, mode, json.dumps(metrics), flush=True)
                if "fine_6_25us" in curves:
                    for mode, curve in curves.items():
                        results[key][mode]["absolute_force_error_Ns"] = force_error(curve, curves["fine_6_25us"], (.095, .15), align=False)
                        results[key][mode]["aligned_force_error_Ns"] = force_error(curve, curves["fine_6_25us"], (0., .04), align=True)
    return results


def timing_spider(experiment, bridge):
    modes = tuple(MODES)[:3]
    results = {}
    for case in ("sweep", "slide", "minus"):
        model = mj.MjModel.from_xml_path(str(run.MODEL))
        model.opt.timestep = DT
        model.opt.noslip_iterations = 10
        model.geom_solref[:, 0] = .002
        if case == "slide":
            model.geom_friction[:, 0] = .15
        samples = {mode: [] for mode in modes}
        for trial in range(7):
            for mode in modes if trial % 2 == 0 else reversed(modes):
                enable = (lambda work: experiment.enable_spider(work, trace=False)) if mode == "material_split" else None
                samples[mode].append(time_run(bridge, model, predict=mode == "rigid_rows", configure=enable, case=case))
        results[case] = {mode: {"samples_us": values, "medians_us": np.median(values, axis=0).tolist()}
                         for mode, values in samples.items()}
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", type=Path, required=True)
    parser.add_argument("--geometry", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("study", choices=("primitives", "spider", "time"))
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    experiment = Experiment(args.library)
    if args.study == "primitives":
        results = primitive_study(experiment, args.output)
    else:
        with geometry(args.geometry):
            bridge = Bridge(args.library)
            if args.study == "spider":
                results = spider_study(experiment, bridge, args.output)
            else:
                results = timing_spider(experiment, bridge)
    (args.output / f"{args.study}.json").write_text(json.dumps(results, indent=2, allow_nan=False) + "\n")


if __name__ == "__main__":
    main()

"""Measure spider servo perturbations, support changes and complete fixed updates."""

import argparse
import csv
import os
import subprocess
from pathlib import Path

import numpy as np


def capture(args):
    """Use a fresh Play session for every trace, with a separate uninstrumented timing run."""
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, OPENBLAS_NUM_THREADS="1")
    if "LD_PRELOAD" in env:
        raise RuntimeError("Run without LD_PRELOAD so the timing processes are uninstrumented")
    env["LD_LIBRARY_PATH"] = str(args.sdk.resolve() / "lib")
    driver = [args.sdk / "bin/termin_python", Path(__file__).with_name("spider_qopt_sensitivity.py"),
              "--scene", args.scene, "--dt", str(args.dt)]

    def record(name, *options, probe=False, replay=None):
        target = output / f"{name}.npz"
        command = [*driver, "--output", target, *options]
        if replay:
            command.extend(["--replay", output / f"{replay}.npz"])
        else:
            command.extend(["--damping-scale", str(args.damping_scale)])
        if probe:
            command.append("--observe-support")
        print(target, flush=True)
        subprocess.run(command, env={**env, "LD_PRELOAD": str(args.observer.resolve())} if probe else env, check=True)

    record("sweep", "--snapshot-extension", args.snapshot_extension, probe=True)
    for case in ("hold", "lift"):
        record(case, "--case", case, probe=True)
    for suffix, kick in (("plus", "1e-14"), ("minus", "-1e-14")):
        record(suffix, "--kick", kick)
        record("flight_" + suffix, "--kick", kick, "--duration", ".2", "--without-collisions")
    record("clamp", "--kick", "2", "--duration", ".1")
    record("clamp_replay", "--duration", ".1", replay="clamp")
    record("replay", replay="sweep")
    for trial in range(3):
        record(f"time{trial}", "--time-updates")


def load(path, name):
    with np.load(path / f"{name}.npz") as trace:
        return dict(trace)


def check_match(expected, actual):
    for field in ("t", "body", "feet", "q", "v", "commanded_effort", "applied_effort", "saturated_motor_count",
                  "active_contact_count", "normal_impulse", "tangent_impulse"):
        np.testing.assert_array_equal(expected[field], actual[field], err_msg=field)


def supports(trace):
    # Positive committed normal force (N), in FEET order, ignoring solver roundoff.
    return (trace["foot_impulse"] > 1.e-5 * trace["t"][1]) @ (1 << np.arange(len(trace["foot_names"])))


def flight_metrics(path, sweep):
    mass = sweep["mass_initial"]
    response = np.linalg.solve(mass, np.eye(len(mass)))[6:, 6:]
    gains = sweep["velocity_gain"]
    if not np.all(gains == gains[0]):
        raise ValueError("The projection assumes a common velocity gain")
    _, modes = np.linalg.eigh(response * gains)
    first = np.flatnonzero(sweep["normal_impulse"] > 0)[0]
    max_foot = 0.
    velocities = []
    for sign in ("plus", "minus"):
        perturbed, flight = load(path, sign), load(path, "flight_" + sign)
        if flight["contact_count"].any():
            raise ValueError("Unexpected collider in the flight control")
        for field in ("feet", "v", "applied_effort"):
            np.testing.assert_array_equal(perturbed[field][:first], flight[field][:first], err_msg=field)
        velocities.append(flight["v"])
        max_foot = max(max_foot, np.linalg.norm(perturbed["feet"] - sweep["feet"], axis=2).max())
    difference = velocities[0] - velocities[1]
    modal = difference @ modes[:, -1]
    speed = np.linalg.norm(difference, axis=1)
    # The decaying mode can fall below roundoff. Measure an envelope instead
    # of dividing successive near-zero samples in the tail.
    end = round(.1 / sweep["t"][1])
    if first <= end or not modal[1]:
        raise ValueError("Expected 100 ms of free flight and a nonzero response to the kick")
    late = slice(round(.08 / sweep["t"][1]), end + 1)
    return dict(first_contact_ms=1000 * sweep["t"][first], mode_step1_rad_s=abs(modal[1]),
                mode_step2_over_step1=modal[2] / modal[1],
                mode_80_100ms_over_step1=abs(modal[late]).max() / abs(modal[1]),
                velocity_step1_rad_s=speed[1], velocity_80_100ms_rad_s=speed[late].max(),
                max_paired_foot_m=max_foot)


def checks(path, sweep):
    clamp = load(path, "clamp")
    if not clamp["saturated_motor_count"][1]:
        raise ValueError("The 2 rad kick did not exercise the motor limit")
    check_match(clamp, load(path, "clamp_replay"))
    check_match(sweep, load(path, "replay"))
    for data in (sweep, clamp):
        limit = data["effort_limit"]
        applied = np.clip(data["commanded_effort"], -limit, limit)
        np.testing.assert_array_equal(applied, data["applied_effort"])
        np.testing.assert_array_equal((applied != data["commanded_effort"]).sum(axis=1), data["saturated_motor_count"])

    trial_us = []
    for i in range(3):
        trace = load(path, f"time{i}")
        check_match(sweep, trace)
        trial_us.append(trace["step_us"][trace["t"] > 1].mean())
    return dict(**flight_metrics(path, sweep), clamp_command_Nm=abs(clamp["commanded_effort"][1]).max(),
                clamp_applied_Nm=abs(clamp["applied_effort"][1]).max(),
                sweep_motor_clips=sweep["saturated_motor_count"].sum(), update_us=np.median(trial_us),
                update_min_us=min(trial_us), update_max_us=max(trial_us),
                ms_per_simulated_s=np.median(trial_us) / (1000 * sweep["t"][1]))


def phase_metrics(data, reference, start, end):
    # Compare endpoint poses and interval means of the held torques. The
    # reference has one or five updates per candidate update.
    stride = round(data["t"][1] / reference["t"][1])
    np.testing.assert_allclose(data["t"], reference["t"][::stride], atol=1.e-12, rtol=0.)
    for key in ("joints", "foot_names"):
        np.testing.assert_array_equal(data[key], reference[key])
    selected = (data["t"] > start) & (data["t"] <= end)
    ref_selected = (reference["t"] > start) & (reference["t"] <= end)

    def distance(key):
        return 1000 * np.linalg.norm((data[key] - reference[key][::stride])[selected], axis=-1).max()

    effort = data["applied_effort"][selected]
    ref_effort = reference["applied_effort"][ref_selected].reshape(len(effort), stride, -1).mean(axis=1)
    support = supports(data)
    impulse = data["normal_impulse"][selected].sum()
    return dict(body_peak_mm=distance("body"), foot_peak_mm=distance("feet"),
                effort_rms_error_Nm=np.sqrt(np.mean((effort - ref_effort)**2)), effort_peak_Nm=abs(effort).max(),
                normal_Ns=impulse, normal_error_Ns=impulse - reference["normal_impulse"][ref_selected].sum(),
                tangent_Ns=data["tangent_impulse"][selected].sum(),
                support_changes=np.count_nonzero(np.diff(support)[selected[1:]]),
                support_disagreement_ms=(support[selected] != supports(reference)[::stride][selected]).sum()
                * data["t"][1] * 1000)


def checkpoints(data):
    mask = supports(data)
    times = data["t"]
    # Save the first transitions even for the unstable control with hundreds
    # of changes. Full traces with every joint and step remain in the NPZ files.
    changes = (np.flatnonzero(np.diff(mask)) + 1)[:12]
    fixed = np.rint(np.array([.1, .2, .5, 1., 1.25, 1.5, 2., 3., 4.]) / times[1]).astype(int)
    hip = list(data["joints"]).index("Middle Left Hip Pitch")
    for i in np.union1d(changes, fixed):
        yield dict(t_ms=round(times[i] * 1000), support_mask=mask[i], body_z_m=data["body"][i, 2],
                   hip_command_Nm=data["commanded_effort"][i, hip], hip_applied_Nm=data["applied_effort"][i, hip],
                   peak_applied_Nm=abs(data["applied_effort"][i]).max(), normal_Ns=data["normal_impulse"][i],
                   **dict(zip(("FL_Ns", "FR_Ns", "ML_Ns", "MR_Ns", "RL_Ns", "RR_Ns"),
                              data["foot_impulse"][i], strict=True)))


def compare(args):
    reference = {case: load(args.reference, case) for case in ("sweep", "hold", "lift")}
    summaries, phases, samples = [], [], []
    for path in (args.reference, *args.cases):
        data = {case: load(path, case) for case in reference}
        sweep = data["sweep"]
        summaries.append(dict(name=path.name, dt_ms=1000 * sweep["t"][1], kd=sweep["velocity_gain"][0],
                              **checks(path, sweep)))
        for case, trace in data.items():
            external = trace["foot_impulse"].sum(axis=1) + trace["other_impulse"]
            np.testing.assert_allclose(external, trace["normal_impulse"], atol=1.e-10, rtol=0)
            samples.extend(dict(name=path.name, case=case, **row) for row in checkpoints(trace))
        for phase, case, start, end in (("landing", "hold", 0., .5), ("stance", "hold", .5, 4.),
                                        ("sweep", "sweep", 1., 4.), ("lift", "lift", 1., 4.)):
            phases.append(dict(name=path.name, phase=phase, **phase_metrics(data[case], reference[case], start, end)))

    args.output.mkdir(parents=True, exist_ok=True)
    for name, rows in (("checks", summaries), ("phases", phases), ("checkpoints", samples)):
        with (args.output / f"{name}.csv").open("w", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=rows[0].keys(), lineterminator="\n")
            writer.writeheader()
            for row in rows:
                writer.writerow({k: f"{v:.8g}" if isinstance(v, float) else v for k, v in row.items()})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(required=True)
    report = modes.add_parser("compare")
    report.set_defaults(run=compare)
    report.add_argument("--output", type=Path, required=True)
    report.add_argument("reference", type=Path)
    report.add_argument("cases", type=Path, nargs="+")
    record = modes.add_parser("capture")
    record.set_defaults(run=capture)
    record.add_argument("--sdk", type=Path, required=True)
    record.add_argument("--scene", type=Path, required=True)
    record.add_argument("--observer", type=Path, required=True)
    record.add_argument("--snapshot-extension", type=Path, required=True)
    record.add_argument("--output", type=Path, required=True)
    record.add_argument("--dt", type=float, choices=(.001, .005), required=True)
    record.add_argument("--damping-scale", type=float, default=1.)
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()

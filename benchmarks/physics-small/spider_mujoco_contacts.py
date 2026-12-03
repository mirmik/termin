"""Record per-foot MuJoCo reactions and signed gaps for the Termin spider comparison.

From the Termin root:
    ../twister-capper/.venv/bin/python benchmarks/physics-small/spider_mujoco_contacts.py sweep sweep.npz

Row k contains the force and impulse over the step ending at t[k], in N and
N s. Row zero contains the initial pose and zero impulse. contact_gap[k] is
the signed foot-to-ground distance at the recorded pose in m.
"""

import argparse
import math
import sys
from pathlib import Path

import mujoco as mj
import numpy as np


def target(run, case, time):
    if case == "hold":
        return 0.0
    if case in ("plus", "minus"):
        phase = min(max((time - 1.0) / 0.24, 0.0), 1.0)
        sign = 1 if case == "plus" else -1
        return sign * 0.55 * (1 - math.cos(math.pi * phase)) / 2
    return run.command(time)


def contact_forces(model, data):
    wrench = np.empty(6)
    for contact_id in range(data.ncon):
        c = data.contact[contact_id]
        if c.efc_address >= 0:
            mj.mj_contactForce(model, data, contact_id, wrench)
            # Contact axes are rows of frame. The world force is on geom2.
            g1, g2 = c.geom
            yield g1, g2, c.frame.reshape(3, 3).T @ wrench[:3]


def record(run, model_path, case, dt, noslip=10, contact_time_constant=None, *,
           step=mj.mj_step, record_force_history=False):
    """The step callback may return (start, duration, forces) for each internal phase."""
    model = mj.MjModel.from_xml_path(str(model_path))
    model.opt.timestep = dt
    model.opt.noslip_iterations = noslip
    if contact_time_constant is not None:
        # Both sides use the same positive-format solref. MuJoCo's default
        # refsafe setting bounds the effective time constant at twice the step.
        if model.npair or np.any(model.geom_solref[:, 1] <= 0):
            raise ValueError("Expected positive-format geom solref and no explicit pairs")
        if not math.isfinite(contact_time_constant) or contact_time_constant < 2 * dt:
            raise ValueError("Contact time constant must be finite and at least twice dt")
        model.geom_solref[:, 0] = contact_time_constant
    if case == "slide":
        model.geom_friction[:, 0] = 0.15
    data = mj.MjData(model)
    ground = model.geom("Static Ground").id
    base = model.body("Spider Body").id
    sites = [model.site(name).id for name in run.FEET]
    geoms = [model.geom(name).id for name in run.FEET]
    if not np.array_equal(model.geom_bodyid[geoms], model.site_bodyid[sites]):
        raise ValueError("Spider foot geometry and site body differ")
    foot_by_geom = {geom: index for index, geom in enumerate(geoms)}
    joints = [model.actuator(i).name for i in range(model.nu)]
    qpos_index = [model.joint(name).qposadr[0] for name in joints]
    hip = model.actuator(run.HIP).id
    mj.mj_forward(model, data)
    # Local z is the outward normal of the reference ground box's top face.
    ground_up = data.geom_xmat[ground].reshape(3, 3)[:, 2].copy()

    t = np.arange(round(run.DURATION / dt) + 1) * dt
    commands = np.array([target(run, case, time) for time in t])
    forces = np.zeros((len(t), len(geoms)))
    other_ground_force = np.zeros(len(t))
    gap = np.empty_like(forces)
    feet = np.empty((len(t), len(geoms), 3))
    body = np.empty((len(t), 3))
    q = np.empty((len(t), len(joints)))
    torque = np.empty_like(q)
    force_history = []

    for k in range(len(t)):
        if k:
            data.ctrl[hip] = commands[k - 1]
            phases = step(model, data)
            if phases is None:
                phases = ((t[k - 1], dt, contact_forces(model, data)),)
            for start, duration, contacts in phases:
                total = 0.
                for g1, g2, world in contacts:
                    if ground not in (g1, g2):
                        continue
                    supported = g2 if g1 == ground else g1
                    vertical = (1 if g1 == ground else -1) * (world @ ground_up)
                    average = vertical * (duration / dt)
                    if supported in foot_by_geom:
                        forces[k, foot_by_geom[supported]] += average
                        total += vertical
                    else:
                        other_ground_force[k] += average
                if record_force_history:
                    force_history.append((start, duration, total))
            mj.mj_kinematics(model, data)
        for i, geom in enumerate(geoms):
            gap[k, i] = mj.mj_geomDistance(model, data, geom, ground, np.inf, None)
        feet[k] = data.site_xpos[sites]
        body[k] = data.xpos[base]
        q[k] = data.qpos[qpos_index]
        torque[k] = data.actuator_force

    if np.any(data.warning.number):
        raise RuntimeError(f"MuJoCo warnings: {data.warning.number}")
    if not all(np.isfinite(array).all() for array in (forces, gap, feet, body, q, torque, other_ground_force)):
        raise ValueError("Nonfinite contact record")
    result = dict(t=t, feet=feet, body=body, q=q, torque=torque, hip_offset_rad=commands,
                  normal_force=forces, normal_impulse=forces * dt, contact_gap=gap, foot_names=run.FEET,
                  other_ground_force=other_ground_force, joints=joints,
                  weight_N=-model.body_mass.sum() * (model.opt.gravity @ ground_up))
    if record_force_history:
        result["force_history"] = np.asarray(force_history).reshape(-1, 3)
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("case", choices=("hold", "sweep", "slide", "plus", "minus"))
    parser.add_argument("output", type=Path)
    parser.add_argument("--twister-root", type=Path, default=Path(__file__).resolve().parents[3] / "twister-capper")
    parser.add_argument("--dt", type=float, choices=(.0005, .001, .002, .005), default=.001)
    parser.add_argument("--contact-time-constant", type=float, help="Set solref time constant in seconds on every geom")
    args = parser.parse_args()
    sys.path.insert(0, str(args.twister_root / "scripts/spider"))
    import run

    np.savez_compressed(args.output, **record(run, run.MODEL, args.case, args.dt,
                                            contact_time_constant=args.contact_time_constant))

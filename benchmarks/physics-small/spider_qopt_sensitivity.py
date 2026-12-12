"""Record paired QOpt spider sweeps with a first-step target or effort change."""

import argparse
import math
import sys
from pathlib import Path
from time import perf_counter_ns

import numpy as np
from termin.bootstrap import bootstrap_player, shutdown_runtime
from termin.engine._engine_native.scene import SceneMode
from termin.geombase import Screw3, Vec3
from termin.physics_fem import (
    FEMArticulationComponent,
    FEMArticulationMotorComponent,
    FEMPhysicsWorldComponent,
    FEMRigidBodyComponent,
)
from termin.scene import TcScene

sys.path.insert(0, str(Path(__file__).resolve().parent))  # Bundled Python omits the script directory.
from spider_contact_probe import ContactProbe  # noqa: E402
from spider_scene_backends import FEET, HIP, entities, physics_scene, position  # noqa: E402


def hip_offset_radians(time):
    # Match the operation order of twister-capper/scripts/spider/run.py.
    return math.radians(2.5) * (1 - math.cos(math.pi * (time - 1))) if 1 < time < 3 else 0.0


def load_efforts(path, joints, times):
    with np.load(path) as trace:
        if list(trace["joints"]) != joints or not np.array_equal(trace["t"][:len(times)], times):
            raise ValueError(f"{path} has incompatible joints or sample times")
        return trace["commanded_effort"][:len(times)]


def record(args, scene, world_name, joints, gains):
    entity = scene.find_entity_by_name
    world = entity(world_name).get_component(FEMPhysicsWorldComponent)
    base = entity("Spider Body")
    body = base.get_component(FEMRigidBodyComponent)
    root = base.get_component(FEMArticulationComponent)
    tree = root.articulation
    feet = [entity(name) for name in FEET]
    motors = [entity(name).get_component(FEMArticulationMotorComponent) for name in joints]
    if not world.telemetry.initialized or root.actuator_dof_indices != list(range(6, tree.dof_count)):
        raise RuntimeError("Expected an initialized, fully actuated floating-base spider")

    times = np.arange(round(args.duration / args.dt) + 1) * args.dt
    effort = None
    if args.replay is not None:
        effort = load_efforts(args.replay, joints, times)
        if args.first_effort is not None:
            effort[1] = load_efforts(args.first_effort, joints, times[:2])[1]
    else:
        servo = entity(HIP).get_tc_component("FEMJointServoComponent")
        initial_target = servo.require_field("target_coordinate")

    arrays = {}
    probe = ContactProbe() if args.observe_support else None
    if probe:
        arrays["foot_impulse"] = np.zeros((len(times), len(feet)))
        arrays["other_impulse"] = np.zeros(len(times))
    elif args.time_updates:
        arrays["step_us"] = np.zeros(len(times))
    if args.snapshot_extension is not None:
        sys.path.insert(0, str(args.snapshot_extension.resolve()))
        import _spider_termin_snapshot as snapshot

        arrays["mass_initial"] = np.reshape(snapshot.mass_matrix(tree), (tree.dof_count, tree.dof_count))
    frames = []
    for step, time in enumerate(times):
        if step:
            if args.case == "lift" and step == round(1 / args.dt) + 1:
                if not body.set_velocity_local(Screw3(Vec3(0., 0., 0.), Vec3(0., 0., 1.5))):
                    raise RuntimeError("The backend rejected the lift velocity")
            if effort is None:
                offset = hip_offset_radians(times[step - 1]) if args.case == "sweep" else 0.
                if step == 1:
                    offset += args.kick
                servo.set_field("target_coordinate", initial_target + math.degrees(offset))
            else:
                for motor, command in zip(motors, effort[step], strict=True):
                    motor.commanded_effort = command
            if probe:
                probe.begin()
            if args.time_updates:
                started = perf_counter_ns()
            scene.update(args.dt)
            if args.time_updates:
                arrays["step_us"][step] = (perf_counter_ns() - started) * 1.e-3

        telemetry = world.telemetry
        if not telemetry.initialized or telemetry.successful_steps != step:
            raise RuntimeError(f"Fixed update {step} failed at t={time:g} s")
        centers = [position(foot) for foot in feet]
        if probe and step:
            _, contacts = probe.read(centers)
            for leg, row in contacts:
                if leg is None:
                    arrays["other_impulse"][step] += row.normal_impulse
                else:
                    arrays["foot_impulse"][step, leg] += row.normal_impulse
        frames.append((
            position(base), centers, tree.coordinates, tree.velocities,
            [motor.commanded_effort for motor in motors], [motor.applied_effort for motor in motors],
            telemetry.contact_count, telemetry.active_contact_count, telemetry.normal_impulse_sum,
            telemetry.saturated_motor_count, telemetry.simulated_time, telemetry.tangent_impulse_sum,
        ))

    names = (
        "body", "feet", "q", "v", "commanded_effort", "applied_effort", "contact_count",
        "active_contact_count", "normal_impulse", "saturated_motor_count", "fixed_time", "tangent_impulse",
    )
    arrays.update((name, np.asarray(values)) for name, values in zip(names, zip(*frames, strict=True), strict=True))
    if not all(np.isfinite(value).all() for value in arrays.values()):
        raise RuntimeError("Nonfinite sensitivity trace")
    np.savez_compressed(
        args.output, **arrays, t=times, joints=joints, foot_names=FEET,
        case=args.case, effort_limit=[motor.maximum_effort for motor in motors],
        position_gain=[gains[name][0] for name in joints],
        velocity_gain=[gains[name][1] for name in joints], kick_rad=args.kick,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scene", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--dt", type=float, required=True)
    parser.add_argument("--duration", type=float, default=4.0)
    parser.add_argument("--case", choices=("sweep", "hold", "lift"), default="sweep")
    instrumentation = parser.add_mutually_exclusive_group()
    instrumentation.add_argument("--observe-support", action="store_true",
                                 help="record per-foot impulses with LD_PRELOAD probe")
    instrumentation.add_argument("--time-updates", action="store_true", help="measure wall time around scene.update")
    parser.add_argument("--kick", type=float, default=0.0, help="first hip target offset in radians")
    parser.add_argument("--damping-scale", type=float, default=1.0, help="scale all servo velocity gains")
    parser.add_argument("--stiffness-scale", type=float, default=1.0, help="scale all servo position gains")
    parser.add_argument("--replay", type=Path, help="disable feedback and replay the recorded commanded efforts")
    parser.add_argument("--first-effort", type=Path, help="take only the first commanded effort from this trace")
    parser.add_argument("--without-collisions", action="store_true")
    parser.add_argument("--snapshot-extension", type=Path, help="capture the initial articulated mass matrix")
    args = parser.parse_args()
    if not all(math.isfinite(x) for x in (args.dt, args.duration, args.kick, args.damping_scale, args.stiffness_scale)):
        parser.error("time, gains and command offsets must be finite")
    if not 0 < args.dt <= args.duration or min(args.damping_scale, args.stiffness_scale) < 0:
        parser.error("require positive dt, at least one step, and nonnegative gains")
    if args.first_effort is not None and args.replay is None:
        parser.error("--first-effort requires --replay")
    if args.replay is not None and (args.kick or args.damping_scale != 1 or args.stiffness_scale != 1):
        parser.error("a replay takes its inputs only from the provided traces")

    source, world_name, joints = physics_scene(args.scene, "termin.qopt", args.case, 0)
    gains = {}
    for entry in entities(source["entities"]):
        for component in entry["components"]:
            if component["type"] == "FEMJointServoComponent":
                data = component["data"]
                data["position_gain"] *= args.stiffness_scale
                data["velocity_gain"] *= args.damping_scale
                gains[entry["name"]] = (data["position_gain"], data["velocity_gain"])
                if args.replay is not None:
                    data["enabled"] = False
        if args.without_collisions:
            entry["components"] = [c for c in entry["components"] if c["type"] != "ColliderComponent"]

    bootstrap_player()
    scene = TcScene.create("QOpt spider sensitivity")
    try:
        scene.load_from_data(source)
        scene.fixed_timestep = args.dt
        scene.time_scale = 1.0
        scene.set_mode(SceneMode.PLAY)
        scene.update(0.0)
        record(args, scene, world_name, joints, gains)
    finally:
        scene.destroy()
        shutdown_runtime()


if __name__ == "__main__":
    main()

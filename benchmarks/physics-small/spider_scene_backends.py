"""Run the saved spider scene through Termin Play with a selected world backend."""
import argparse
import json
import math
from pathlib import Path
from time import perf_counter_ns

import numpy as np
from termin_modules import CppModuleBackend, ModuleRuntime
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

FEET = [f"{row} {side} Foot Contact" for row in ("Front", "Middle", "Rear") for side in ("Left", "Right")]
HIP = "Middle Left Hip Pitch"


def entities(roots):
    for entity in roots:
        yield entity
        yield from entities(entity.get("children", []))


def physics_scene(path, backend, case, noslip_iterations):
    source = json.loads(path.read_text())["scene"]
    world_names = []
    joints = []
    for entity in entities(source["entities"]):
        # Strip assets and editor helpers for a headless run of the authored
        # bodies and their existing FEM servos.
        entity["components"] = [
            component for component in entity["components"]
            if component["type"].startswith("FEM")
            or component["type"] in ("ColliderComponent", "RotatorComponent")
        ]
        for component in entity["components"]:
            if component["type"] == "FEMPhysicsWorldComponent":
                world_names.append(entity["name"])
                data = component["data"]
                data["backend_id"] = backend
                if backend == "mujoco":
                    data["mujoco_noslip_iterations"] = noslip_iterations
                if case == "slide":
                    data["contact_friction_coefficient"] = 0.15
            elif component["type"] == "RotatorComponent":
                joints.append(entity["name"])
    world_name, = world_names
    return source, world_name, joints


def position(entity):
    value = entity.transform.global_position
    return value.x, value.y, value.z


def orientation(entity):
    value = entity.transform.global_rotation
    return value.x, value.y, value.z, value.w


def hip_offset_degrees(time):
    if 1.0 < time < 3.0:
        return 2.5 * (1.0 - math.cos(math.pi * (time - 1.0)))
    return 0.0


def record(scene, world, args, joints):
    entity = scene.find_entity_by_name
    base = entity("Spider Body")
    body = base.get_component(FEMRigidBodyComponent)
    articulation = base.get_component(FEMArticulationComponent)
    feet = [entity(name) for name in FEET]
    rotators = [entity(name).get_tc_component("RotatorComponent") for name in joints]
    motors = [entity(name).get_component(FEMArticulationMotorComponent) for name in joints]
    servo = entity(HIP).get_tc_component("FEMJointServoComponent")
    target = servo.require_field("target_coordinate")

    times = np.arange(round(4.0 / args.dt) + 1) * args.dt
    sample_count = len(times)
    base_positions = np.empty((sample_count, 3))
    base_orientations = np.empty((sample_count, 4))
    foot_positions = np.empty((sample_count, len(feet), 3))
    coordinates = np.empty((sample_count, len(joints)))
    efforts = np.empty_like(coordinates)
    counters = {
        name: np.empty(sample_count)
        for name in ("active_contact_count", "sliding_contact_count", "minimum_contact_gap",
                     "normal_impulse_sum", "tangent_impulse_sum", "tangent_speed_linf", "friction_work")
    }
    step_us = np.zeros(sample_count)

    def sample(index):
        base_positions[index] = position(base)
        base_orientations[index] = orientation(base)
        foot_positions[index] = [position(foot) for foot in feet]
        coordinates[index] = [math.radians(rotator.require_field("coordinate")[0]) for rotator in rotators]
        efforts[index] = [motor.applied_effort for motor in motors]
        telemetry = world.telemetry
        # Select the same common metrics for both engines.
        counters["active_contact_count"][index] = telemetry.active_contact_count
        counters["sliding_contact_count"][index] = telemetry.sliding_contact_count
        counters["minimum_contact_gap"][index] = telemetry.minimum_contact_gap
        counters["normal_impulse_sum"][index] = telemetry.normal_impulse_sum
        counters["tangent_impulse_sum"][index] = telemetry.tangent_impulse_sum
        counters["tangent_speed_linf"][index] = telemetry.tangent_speed_linf
        counters["friction_work"][index] = telemetry.friction_work

    sample(0)
    event_index = round(1.0 / args.dt)
    for index, time in enumerate(times[:-1]):
        if index == event_index and args.case in ("slide", "lift"):
            velocity = Vec3(0.45, 0.0, 0.0) if args.case == "slide" else Vec3(0.0, 0.0, 1.5)
            if not body.set_velocity_local(Screw3(Vec3(0.0, 0.0, 0.0), velocity)):
                raise RuntimeError("The backend rejected the floating-base velocity")
        if args.case == "sweep":
            servo.set_field("target_coordinate", target + hip_offset_degrees(time))
        started = perf_counter_ns()
        scene.update(args.dt)
        step_us[index + 1] = (perf_counter_ns() - started) * 1.0e-3
        if not articulation.initialized or not world.telemetry.initialized:
            raise RuntimeError(f"The physics world failed during step {index + 1}")
        sample(index + 1)

    successful_steps = world.telemetry.successful_steps
    if successful_steps != sample_count - 1:
        raise RuntimeError(f"Expected {sample_count - 1} fixed updates, got {successful_steps}")
    scene.set_mode(SceneMode.STOP)
    scene.editor_update(args.dt)
    if world.telemetry.successful_steps != successful_steps:
        raise RuntimeError("The physics world advanced after Stop")

    arrays = {
        "t": times, "body": base_positions, "orientation_xyzw": base_orientations, "feet": foot_positions,
        "q": coordinates, "torque": efforts, "step_us": step_us, **counters,
    }
    if not all(np.isfinite(value).all() for value in arrays.values()):
        raise RuntimeError("The physics world produced a non-finite trajectory")
    active = counters["active_contact_count"] > 0
    if not active[1:event_index].any() or not active[-event_index // 4:].any():
        raise RuntimeError("The robot did not land and settle")
    if args.case == "slide" and (
        counters["tangent_impulse_sum"][event_index:].sum() <= 0.0
        or counters["tangent_speed_linf"][event_index:].max() < 0.1
    ):
        raise RuntimeError("The slide did not produce moving frictional contact")
    if args.case == "lift" and active[event_index + 1:].all():
        raise RuntimeError("The robot did not leave the ground")
    np.savez_compressed(args.output, **arrays, joints=joints, foot_names=FEET, backend=args.backend, case=args.case)
    print(
        f"{args.backend} {args.case} | {successful_steps} steps | "
        f"median update {np.median(step_us[event_index + 1:]):.1f} µs | "
        f"normal impulse {counters['normal_impulse_sum'].sum():.3f} N·s"
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scene", type=Path, required=True)
    parser.add_argument("--backend", choices=("termin.qopt", "mujoco"), required=True)
    parser.add_argument("--case", choices=("hold", "sweep", "slide", "lift"), default="sweep")
    parser.add_argument("--dt", type=float, choices=(0.0005, 0.001, 0.002, 0.005), default=0.001)
    parser.add_argument("--mujoco-package", type=Path,
                        default=Path(__file__).resolve().parents[2] / "build/packages/mujoco",
                        help="Directory containing physics_world_mujoco.module")
    parser.add_argument("--mujoco-noslip-iterations", type=int, default=0)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    source, world_name, joints = physics_scene(args.scene, args.backend, args.case, args.mujoco_noslip_iterations)

    bootstrap_player()
    runtime = ModuleRuntime()
    scene = TcScene.create("Spider backend comparison")
    try:
        if args.backend == "mujoco":
            runtime.register_cpp_backend(CppModuleBackend())
            if not runtime.discover(str(args.mujoco_package)) or not runtime.load_module("physics_world_mujoco"):
                raise RuntimeError(f"Failed to load MuJoCo package {args.mujoco_package}: {runtime.last_error}")
        scene.load_from_data(source)
        scene.fixed_timestep = args.dt
        scene.time_scale = 1.0
        scene.set_mode(SceneMode.PLAY)
        scene.update(0.0)
        world = scene.find_entity_by_name(world_name).get_component(FEMPhysicsWorldComponent)
        if not world.telemetry.initialized:
            raise RuntimeError(f"The physics world could not start backend {args.backend}")
        record(scene, world, args, joints)
    finally:
        scene.destroy()
        try:
            if not runtime.shutdown():
                raise RuntimeError(runtime.last_error)
        finally:
            shutdown_runtime()


if __name__ == "__main__":
    main()

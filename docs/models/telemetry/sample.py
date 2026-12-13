"""Report one row per accepted step of a Termin example, using the installed SDK."""

import argparse
import csv
import math
from pathlib import Path

from termin.physics_fem import (
    FEMArticulationComponent,
    FEMArticulationMotorComponent,
    FEMPhysicsWorldComponent,
)
from termin.player.headless import HeadlessRuntime


def entity(scene, name):
    node = scene.find_entity_by_name(name)
    if node is None:
        raise LookupError(f"Missing entity {name!r} in the selected example")
    return node


def component(scene, name, kind):
    item = entity(scene, name).get_component(kind)
    if item is None:
        raise LookupError(f"{name!r} is missing {kind.__name__}")
    return item


def probe(scene, case):
    if case == "servo":
        stand = component(scene, "Servo Stand", FEMArticulationComponent)
        motor = component(scene, "Servo Joint", FEMArticulationMotorComponent)

        def joint():
            return {
                "angle_deg": math.degrees(stand.articulation.coordinates[0]),
                "speed_rad_s": stand.articulation.velocities[0],
                "command_Nm": motor.commanded_effort,
                "applied_Nm": motor.applied_effort,
            }

        return joint

    name = "Robot Base" if case == "robot" else "Falling Maximal Body"
    body = entity(scene, name)
    return lambda: {"height_m": body.transform.global_position[2]}


def sample(project: Path, case: str, count: int, output: Path) -> None:
    run = HeadlessRuntime(project.resolve(), "Scenes/Main.scene")
    try:
        run.initialize()
        world = component(run.scene, "FEM Physics World", FEMPhysicsWorldComponent)
        read_local = probe(run.scene, case)
        dt = run.scene.fixed_timestep
        with output.open("x", encoding="utf-8", newline="") as stream:
            for index in range(1, count + 1):
                run.step(dt)
                t = world.telemetry
                if not t.initialized or t.successful_steps != index:
                    raise RuntimeError(f"Expected {index} accepted steps, got {t.successful_steps}")
                row = {
                    "step": index,
                    "time_s": t.simulated_time,
                    **read_local(),
                    "power_W": t.motor_power,
                    "work_J": t.motor_work,
                    "energy_J": t.total_energy,
                    "contacts": t.contact_count,
                    "active": t.active_contact_count,
                    "sliding": t.sliding_contact_count,
                    "reaction_N": t.normal_reaction_sum,
                    "gap_m": t.minimum_contact_gap,
                }
                if index == 1:
                    writer = csv.DictWriter(stream, fieldnames=list(row))
                    writer.writeheader()
                writer.writerow(row)
    finally:
        run.shutdown()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("case", choices=["servo", "drop", "robot"])
    parser.add_argument("project", type=Path, help="directory with Scenes/Main.scene")
    parser.add_argument("output", type=Path, help="new CSV file")
    parser.add_argument("--steps", type=int, default=3000)
    args = parser.parse_args()
    if args.steps < 1:
        parser.error("--steps must be positive")
    sample(args.project, args.case, args.steps, args.output)

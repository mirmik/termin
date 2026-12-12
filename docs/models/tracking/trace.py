"""Sample either point-tracking project in a dedicated SDK Python process."""
from math import dist
from pathlib import Path
import sys

from termin.kinematic import ArticulationComponent
from termin.player.headless import HeadlessRuntime


def trace(project: Path) -> None:
    runtime = HeadlessRuntime(project.resolve(), "Scenes/Main.scene")
    try:
        runtime.initialize()
        arm = runtime.scene.find_entity_by_name("Arm Root")
        target = runtime.scene.find_entity_by_name("Moving Target")
        if arm is None or target is None:
            raise RuntimeError("The scene must contain Arm Root and Moving Target")
        owner = arm.get_component(ArticulationComponent)
        if owner is None:
            raise RuntimeError("Arm Root must have an ArticulationComponent")
        for frame in range(1, 481):
            runtime.step(1 / 120)
            if frame not in (1, 60, 120, 240, 480):
                continue
            if not owner.initialized:
                raise RuntimeError(owner.diagnostic)
            model = owner.articulation
            tip = model.point_position(2, (1.35, 0.0, 0.0))
            goal = tuple(target.transform.global_position)
            print(f"{frame:3d}  {frame / 120:.4f} s  {dist(tip, goal):.5f} m  tip={tip}  target={goal}")
    finally:
        runtime.shutdown()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("Pass the directory of a Termin point-tracking project")
    trace(Path(sys.argv[1]))

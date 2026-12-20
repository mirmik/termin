"""Run from the Termin checkout with sdk/bin/termin_python -I docs/diagnostics/player_series.py."""

from itertools import pairwise
from pathlib import Path
from tempfile import mkdtemp

from termin.geombase import Pose3, Vec3
from termin.player import PlayerRuntime
from termin.stdlib import sync_stdlib


def capture_at(player, pose, path):
    """Borrow the game camera for one redraw, including when a controller owns it."""
    if path.exists():
        raise FileExistsError(path)
    transform = player.camera.entity.transform
    original = transform.global_pose
    try:
        transform.set_global_pose(pose)
        player.capture(path)
    finally:
        transform.set_global_pose(original)


def capture_views(player, output, views):
    for index, (name, pose) in enumerate(views, 1):
        capture_at(player, pose, output / f"view-{index:02d}-{name}.png")


def capture_steps(player, output, pose, steps):
    """Count engine updates from entry, keeping the same viewpoint throughout."""
    steps = tuple(steps)
    if any(type(n) is not int or n < 0 for n in steps) or any(b <= a for a, b in pairwise(steps)):
        raise ValueError("Expected strictly increasing non-negative step numbers")
    scene = player.scene
    camera = player.camera.entity
    previous = 0
    for target in steps:
        count = target - previous
        if player.step(1 / 60, count=count, render=False) != count or not player.running:
            raise RuntimeError(f"Player stopped before capture at step {target}")
        current = player.camera
        if current is None or not scene.equal(player.scene) or current.entity != camera:
            raise RuntimeError(f"Scene or camera changed by step {target}")
        capture_at(player, pose, output / f"step-{target:04d}.png")
        previous = target


def main():
    root = Path("test-projects/desktop-physics-showcase").resolve()
    sync_stdlib(root)
    with PlayerRuntime.controlled(root, "Scenes/Main.scene", size=(800, 500)) as player:
        player.wait_for_resources()
        if player.camera is None:
            raise RuntimeError("The primary viewport needs a camera")
        output = Path(mkdtemp(prefix="shots-", dir=Path.cwd()))
        print(output, flush=True)

        target = Vec3(0, 2, 4)
        capture_views(player, output, [
            ("left", Pose3.looking_at(Vec3(-15, -15, 10), target)),
            ("right", Pose3.looking_at(Vec3(15, -15, 10), target)),
            ("top", Pose3.looking_at(Vec3(0, 2, 22), target, up=Vec3(0, 1, 0))),
        ])
        front = Pose3.looking_at(Vec3(0, -19, 8), target)
        capture_steps(player, output, front, steps=[0, 30, 60, 90])


if __name__ == "__main__":
    main()

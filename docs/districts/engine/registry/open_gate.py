"""Open the scene saved by gate.cpp in a process with Python components."""

from pathlib import Path
import sys

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.scene import SceneMode, TcScene


def move_gate(path):
    scene = TcScene.create("Gate")
    try:
        scene.from_json_string(path.read_text(encoding="utf-8"))
        door = scene.find_entity_by_name("Door")
        if door is None:
            raise RuntimeError("Door not found")
        mover = door.get_python_component("TweenManagerComponent")
        if mover is None:
            raise RuntimeError("TweenManagerComponent not found")
        scene.set_mode(SceneMode.PLAY)
        mover.move(door.transform, (4, 0, 0), duration=2)
        for dt in (0, 1, 1):
            scene.update(dt)
            print(type(mover).__name__, door.transform.local_position().x)
    finally:
        scene.destroy()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("usage: open_gate.py <input.json>")
    bootstrap_player()
    try:
        move_gate(Path(sys.argv[1]))
    finally:
        shutdown_player()

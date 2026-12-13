"""Two scenes in one EngineCore. Run with sdk/bin/termin_python."""

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.engine import EngineCore, SceneKey, SceneRole
from termin.geombase import Vec3
from termin.scene import PythonComponent, SceneMode, publish_python_component


class Cutter(PythonComponent):
    def __init__(self):
        super().__init__()
        self.active_in_editor = True
        self.fixed_steps = 0
        self.frame_calls = 0
        self.frame_dt = 0.0

    def fixed_update(self, h):
        transform = self.entity.transform
        p = transform.local_position()
        transform.set_local_position(Vec3(p.x + 4 * h, p.y, p.z))
        self.fixed_steps += 1

    def update(self, dt):
        self.frame_calls += 1
        self.frame_dt = dt


def launch(manager, name, h):
    scene = manager.create_scene(SceneKey(name, SceneRole.RUNTIME))
    if scene is None:
        raise RuntimeError(f"Cannot create {name}")
    scene.fixed_timestep = h
    boat = Cutter()
    scene.create_entity("Cutter").add_component(boat)
    if not manager.set_mode(scene, SceneMode.PLAY):
        raise RuntimeError(f"Cannot start {name}")
    return scene, boat


def trip(engine, instructions):
    manager = engine.scene_manager
    north = launch(manager, "North", 1 / 64)
    south = launch(manager, "South", 1 / 2048)
    for interval, mode, scale in instructions:
        if not manager.set_mode(south[0], mode):
            raise RuntimeError("Cannot change the mode of South")
        south[0].time_scale = scale
        before = [(boat.fixed_steps, boat.frame_calls) for scene, boat in (north, south)]
        engine.tick(interval)
        frame = []
        for (scene, boat), (fixed, calls) in zip((north, south), before, strict=True):
            frame.append((
                boat.fixed_steps - fixed,
                boat.frame_dt if boat.frame_calls > calls else None,
                boat.entity.transform.local_position().x,
                scene.accumulated_time,
            ))
        yield frame


if __name__ == "__main__":
    bootstrap_player()
    engine = EngineCore()
    try:
        publish_python_component(Cutter, owner="cutters")
        frames = [
            (1, SceneMode.PLAY, 1),
            (0, SceneMode.PLAY, 0),
            (0, SceneMode.PLAY, 1),
        ]
        for frame in trip(engine, frames):
            print(frame)
    finally:
        engine.shutdown()
        shutdown_player()

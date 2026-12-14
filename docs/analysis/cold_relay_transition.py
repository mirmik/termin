"""Exercise source Player on a disposable ChronoSquad copy with game modules."""

import argparse
import time
from functools import partial
from pathlib import Path
from unittest.mock import patch

from termin.engine import SceneLoadState, SceneTransitionState, world_context
from termin.player import PlayerRuntime
from termin.project_modules import runtime_scene
from termin.render import scene_render_state
from termin.stdlib import sync_stdlib

MENU = "Scenes/MainMenu.scene"
MISSION = "Scenes/ColdRelay.scene"


class TransitionProbe(PlayerRuntime):
    def frame(self):
        self.last_time = time.perf_counter() - 1 / 60
        super()._tick()
        if not self.running:
            raise RuntimeError("Player stopped during the transition")

    def _tick(self):
        for _ in range(4):
            self.frame()
        menu = self.scene
        assert menu.name == MENU
        world = world_context(menu)
        assert world.preload_scene(MISSION)
        started = time.monotonic()
        frames = 0
        while world.scene_load_status.pending:
            self.frame()
            frames += 1
            assert world.primary_scene.equal(menu)
            if time.monotonic() - started > 60:
                raise TimeoutError("ColdRelay did not finish loading")
        status = world.scene_load_status
        assert status.state == SceneLoadState.READY, status.error
        assert len(self._engine.runtime_scenes()) == 2
        print("SMOKE ready", frames, world.scene_identities, flush=True)
        assert world.transition_to(MISSION)
        self.frame()
        status = world.scene_load_status
        assert status.transition == SceneTransitionState.SUCCEEDED, status.error
        assert self.scene_name == MISSION
        assert scene_render_state(self.scene).has_sky_visibility
        assert self.scene.count_components_of_type("UnknownComponent") == 0
        assert self.viewport and self._input_manager
        print("SMOKE switched", self.scene_name, self.scene.entity_count(), flush=True)
        for _ in range(10):
            self.frame()
            assert self.scene_name == MISSION
        print("SMOKE finished", flush=True)
        self.request_quit()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("mode", choices=("inline", "background"))
    args = parser.parse_args()
    sync_stdlib(args.project)
    game = TransitionProbe(args.project, MENU, width=960, height=540, fullscreen=False)
    if args.mode == "inline":
        return game.run()
    install = partial(runtime_scene.install_project_scene_provider, background=True)
    with patch.object(runtime_scene, "install_project_scene_provider", install):
        return game.run()


if __name__ == "__main__":
    raise SystemExit(main())

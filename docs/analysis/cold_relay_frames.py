"""Profile the first mission frames or stall only the menu on an isolated display."""

import argparse
import ctypes
import os
import sys
from pathlib import Path
from time import monotonic, sleep
from unittest.mock import patch

from termin.base.profiler import Profiler
from termin.engine import SceneResourcePolicy, WorldContext, collect_scene_resources, world_context
from termin.stdlib import sync_stdlib

# The SDK interpreter runs in isolated mode without the script directory.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from cold_relay_menu import MENU, MISSION, MenuProbe


class FrameProbe(MenuProbe):
    sample = None

    def frame(self):
        profiler = Profiler.instance()
        profiler.begin_frame()
        self.sample = {"i": self.index, "start": monotonic()}
        try:
            with profiler.section("Player"):
                super().frame()
        finally:
            profiler.end_frame()
            print("MARK", self.sample, flush=True)
            self.sample = None
            self.index += 1

    def _sync_surface_size(self):
        super()._sync_surface_size()
        if self.sample is not None:
            self.sample["post_poll"] = monotonic()

    def _reconcile_primary_scene(self):
        if self.sample is not None:
            self.sample["engine_done"] = monotonic()
        super()._reconcile_primary_scene()

    def _present(self):
        if self.sample is None:
            return super()._present()
        self.sample["scene"] = self.scene_name
        self.sample["present"] = monotonic()
        with Profiler.instance().section("Present"):
            super()._present()
        self.sample["returned"] = monotonic()

    def _tick(self):
        self.index = 0
        if self.stall is not None:
            # Keep the control independent of the mission and section profiling.
            for i in range(165):
                print("MARK", {"i": i, "start": monotonic()}, flush=True)
                if i == 55:
                    sleep(self.stall)
                super().frame()
            self.request_quit()
            return

        profiler = Profiler.instance()
        profiler.clear_history()
        profiler.enabled = True
        try:
            for _ in range(4):
                self.frame()
            (menu,) = self.scene.get_components_of_type("MainMenu")
            world = world_context(self.scene)
            menu.open_page("levels")
            menu.select_mission(next(i for i, m in enumerate(menu.missions) if m.scene == MISSION))
            self.frame()
            if self.policy is not None:
                # Change only the policy on the menu's real transition request.
                transition = WorldContext.transition_to

                def request(context, identity):
                    assert identity == MISSION
                    return transition(context, identity, resources=self.policy)

                with patch.object(WorldContext, "transition_to", request):
                    self.launch(menu, world)
            else:
                self.launch(menu, world)
            self.wait_for_scene(world, MISSION)
            if self.capture:
                self.capture_frame(1)
            for _ in range(19):
                self.frame()
            if self.capture:
                self.capture_frame(20)
            if self.repeat:
                for target in (MENU, MISSION):
                    if not world.transition_to(target):
                        raise RuntimeError(f"Transition rejected for {target}")
                    self.wait_for_scene(world, target)
                    for _ in range(5):
                        self.frame()
        finally:
            profiler.enabled = False
            if self.dump(os.fsencode(self.output)) != 0:
                raise OSError(f"Cannot save {self.output}")
        self.request_quit()

    def capture_frame(self, index):
        # Readback synchronizes the device. Never use a capture run for timings.
        width, height = self.display.framebuffer_size()
        path = self.output.with_suffix(f".{index}.{width}x{height}.rgba")
        path.write_bytes(self.pixels())

    def wait_for_scene(self, world, target):
        deadline = monotonic() + 60
        while self.scene_name != target:
            self.frame()
            status = world.scene_load_status
            if not status.pending and self.scene_name != target:
                raise RuntimeError(f"Failed to enter {target}: {status.error}")
            if monotonic() > deadline:
                raise TimeoutError(target)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("output", type=Path, help="Native profile file (unused for menu-only control)")
    parser.add_argument("--capture", action="store_true", help="Save RGBA8 frames 1 and 20 beside the profile")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--repeat", action="store_true")
    mode.add_argument("--menu-stall", type=float, help="Seconds to pause before frame 55")
    policy = parser.add_mutually_exclusive_group()
    policy.add_argument("--snow-only", action="store_true", help="Prepare just the two snow materials on first entry")
    policy.add_argument("--skip-resources", action="store_true", help="Skip automatic preparation on first entry")
    args = parser.parse_args()
    sync_stdlib(args.project)
    game = FrameProbe(args.project, MENU, width=960, height=540, fullscreen=False)
    assert game._background_scene_loading
    game.repeat = args.repeat
    game.capture = args.capture
    game.policy = None
    if args.skip_resources:
        game.policy = SceneResourcePolicy.skip()
    elif args.snow_only:
        from cold_relay_assets import select_snow

        game.policy = SceneResourcePolicy.custom(lambda scene: select_snow(collect_scene_resources(scene)))
    game.stall = args.menu_stall
    game.output = args.output
    if game.stall is None:
        game.dump = ctypes.CDLL(None).dump_frames
        game.dump.argtypes = [ctypes.c_char_p]
        game.dump.restype = ctypes.c_int
    return game.run()


if __name__ == "__main__":
    raise SystemExit(main())

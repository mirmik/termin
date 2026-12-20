"""Profile the first mission frames or stall only the menu on an isolated display."""

import argparse
import ctypes
import os
import sys
from pathlib import Path
from time import monotonic, sleep
from unittest.mock import patch

from termin.base.profiler import Profiler
from termin.engine import SceneLoadState, SceneResourcePolicy, WorldContext, collect_scene_resources, world_context
from termin.stdlib import sync_stdlib

# The SDK interpreter runs in isolated mode without the script directory.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from cold_relay_menu import MENU, MISSION, MenuProbe


class FrameProbe(MenuProbe):
    sample = None

    def launch(self, menu, world):
        request = super().launch(menu, world)
        if self.join_preload:
            # Keep the real Enter and its timestamp, but require a complete preload.
            assert world.preload_scene(MISSION) and world.scene_load_status.id == request
        return request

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
        if self.fixed_step:
            # Player has polled SDL and will pass this delta to tick_and_render.
            self.delta_time = 1.0 / 60.0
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
        if ctypes.CDLL(None).begin_capture() != 0:
            raise RuntimeError("Cannot create profiler capture")
        try:
            for _ in range(4):
                self.frame()
            (menu,) = self.scene.get_components_of_type("MainMenu")
            world = world_context(self.scene)
            menu.open_page("levels")
            menu.select_mission(next(i for i, m in enumerate(menu.missions) if m.scene == MISSION))
            self.frame()
            first = self.scene
            if self.preload:
                assert world.preload_scene(MISSION)
                self.wait_in_menu(world, first)
                assert world.scene_load_status.state == SceneLoadState.READY
                assert len(self._engine.runtime_scenes()) == 2
                print("PRELOADED", self.index, flush=True)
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
            if self.cancel_upload:
                self.wait_in_menu(world, first, until_upload=True)
                assert world.scene_load_status.pending and len(self._engine.runtime_scenes()) == 1
                print("CANCEL in flight", self.index, flush=True)
                self.request_quit()
                return
            if self.retry_upload:
                self.wait_in_menu(world, first)
                status = world.scene_load_status
                kind = "mesh" if os.environ.get("PROBE_MESH_UPLOADS") == "reject" else "texture"
                assert status.state == SceneLoadState.FAILED and f"{kind} publication" in status.error
                assert len(self._engine.runtime_scenes()) == 1 and menu._destination is None
                print("RETRY after", status.error, flush=True)
                assert self.launch(menu, world) > status.id
            self.wait_for_scene(world, MISSION)
            self.sample_entry(0)
            for cycle in range(self.cycles):
                for target in (MENU, MISSION):
                    if not world.transition_to(target):
                        raise RuntimeError(f"Transition rejected for {target}")
                    self.wait_for_scene(world, target)
                    self.sample_entry(cycle + 1)
                    if self.cycles > 1:
                        assert len(self._engine.runtime_scenes()) == 2
                        print("CYCLE", cycle + 1, target, flush=True)
                        ctypes.CDLL(None).sample_memory()
        finally:
            profiler.enabled = False
            if self.dump(os.fsencode(self.output)) != 0:
                raise OSError(f"Cannot save {self.output}")
        self.request_quit()

    def wait_in_menu(self, world, first, until_upload=False):
        deadline = monotonic() + 60
        while world.scene_load_status.pending:
            self.frame()
            assert world.primary_scene.equal(first) and self.scene_name == MENU
            if until_upload and ctypes.CDLL(None).upload_pending():
                return
            if monotonic() > deadline:
                raise TimeoutError("Waiting for preload or controlled upload failure")

    def sample_entry(self, cycle):
        capture = self.capture and self.scene_name == MISSION
        if capture:
            self.capture_frame(cycle, 1)
        for _ in range(19):
            self.frame()
        if capture:
            self.capture_frame(cycle, 20)

    def capture_frame(self, cycle, index):
        # Readback synchronizes the device. Never use a capture run for timings.
        width, height = self.display.framebuffer_size()
        suffix = f".return{cycle}" if cycle else ""
        path = self.output.with_suffix(f"{suffix}.{index}.{width}x{height}.rgba")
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
    parser.add_argument("--capture", action="store_true", help="Save RGBA8 frames 1 and 20 of each mission entry")
    parser.add_argument("--fixed-step", action="store_true", help="Use a 1/60 s simulation step for image comparison")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--repeat", action="store_true")
    mode.add_argument("--cycles", type=int, default=0, help="Additional menu/mission round trips with VMA samples")
    mode.add_argument("--menu-stall", type=float, help="Seconds to pause before frame 55")
    policy = parser.add_mutually_exclusive_group()
    parser.add_argument("--join-preload", action="store_true", help="Request a full preload on the pending transition")
    policy.add_argument("--preload", action="store_true")
    policy.add_argument("--cancel-upload", action="store_true", help="Requires PROBE_UPLOADS=observe")
    policy.add_argument("--retry-upload", action="store_true", help="Reject the first texture or mesh publication")
    policy.add_argument("--snow-only", action="store_true", help="Prepare just the two snow materials on first entry")
    policy.add_argument("--skip-resources", action="store_true", help="Skip automatic preparation on first entry")
    args = parser.parse_args()
    if args.fixed_step and not args.capture:
        parser.error("--fixed-step is only for --capture, not timing runs")
    if args.join_preload and (args.preload or args.skip_resources or args.snow_only):
        parser.error("--join-preload requires a standard transition without an earlier preload")
    sync_stdlib(args.project)
    game = FrameProbe(args.project, MENU, width=960, height=540, fullscreen=False)
    assert game._background_scene_loading
    game.cycles = 1 if args.repeat else args.cycles
    game.preload = args.preload
    game.join_preload = args.join_preload
    game.cancel_upload = args.cancel_upload
    game.retry_upload = args.retry_upload
    game.capture = args.capture
    game.fixed_step = args.fixed_step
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

"""Linux SDL2 source Player smoke. Run on a disposable ChronoSquad project."""

import argparse
import ctypes
import os
from pathlib import Path
from tempfile import TemporaryDirectory
from threading import Event
from time import monotonic
from unittest.mock import patch

import numpy as np

from termin.engine import SceneLoadState, SceneTransitionState, world_context
from termin.player import PlayerRuntime
from termin.project_modules import runtime_scene
from termin.render import scene_render_state
from termin.stdlib import sync_stdlib

MENU = "Scenes/MainMenu.scene"
MISSION = "Scenes/ColdRelay.scene"


def press(window, key):
    """Send SDL_KEYDOWN/UP through the same window queue as physical input."""
    sdl = ctypes.CDLL("libSDL2-2.0.so.0")
    sdl.SDL_GetScancodeFromKey.argtypes = [ctypes.c_int]
    sdl.SDL_PushEvent.argtypes = [ctypes.c_void_p]
    for event_type in (0x300, 0x301):
        # SDL2 SDL_KeyboardEvent fields through keysym.sym, remaining union zeroed.
        event = (ctypes.c_uint32 * 14)(event_type, 0, window.window_id(), int(event_type == 0x300),
                                       sdl.SDL_GetScancodeFromKey(key), key)
        if sdl.SDL_PushEvent(event) != 1:
            raise RuntimeError("SDL did not accept the key event")


def pointer_burst(window):
    """Queue motion and a full click between opening a document and its first draw."""
    sdl = ctypes.CDLL("libSDL2-2.0.so.0")
    sdl.SDL_PushEvent.argtypes = [ctypes.c_void_p]
    for kind in (0x400, 0x401, 0x400, 0x402):
        # SDL2 mouse events have a common header through 'which', then a
        # uint32 motion state or four bytes (button, state, clicks, padding).
        state = 0 if kind == 0x400 else 1 | (int(kind == 0x401) << 8) | (1 << 16)
        event = (ctypes.c_uint32 * 14)(kind, 0, window.window_id(), 0, state, 10, 10)
        if sdl.SDL_PushEvent(event) != 1:
            raise RuntimeError("SDL did not accept the mouse event")


class MenuProbe(PlayerRuntime):
    pointer_on_pause = False

    def frame(self):
        super()._tick()
        if not self.running:
            raise RuntimeError("Player stopped during the transition")

    def pixels(self):
        width, height = self.display.framebuffer_size()
        rgba = np.empty(width * height * 4, dtype=np.float32)
        device = self.rendering_manager.render_engine.tgfx2_device
        assert device.read_texture_rgba_float(self.display.color_tex, rgba)
        return np.rint(np.clip(rgba, 0, 1) * 255).astype(np.uint8).tobytes()

    def launch(self, menu, world):
        menu._view.focus(menu._view.play)
        press(self.window, 13)
        self.frame()
        status = world.scene_load_status
        assert status.pending and status.identity == MISSION, status
        assert menu._request_id == status.id
        return status.id

    def _tick(self):
        for _ in range(4):
            self.frame()
        first = self.scene
        menu, = first.get_components_of_type("MainMenu")
        world = world_context(first)
        self.world = world
        menu.open_page("levels")
        index = next(i for i, mission in enumerate(menu.missions) if mission.scene == MISSION)
        menu.select_mission(index)
        self.frame()
        request = self.launch(menu, world)
        if self.mode in ("retry", "shader-retry"):
            while world.scene_load_status.pending:
                self.frame()
            assert world.scene_load_status.transition == SceneTransitionState.FAILED
            if self.mode == "shader-retry":
                assert self.shader_marker.exists() and "chronosquad-fog-of-war" in world.scene_load_status.error
                print("SMOKE compiler failure retained menu", flush=True)
            assert menu._destination is None and world.primary_scene.equal(first)
            assert len(self._engine.runtime_scenes()) == 1
            previous = request
            request = self.launch(menu, world)
            assert request > previous
        times = [monotonic()]
        while world.scene_load_status.pending:
            self.frame()
            status = world.scene_load_status
            assert status.id == request, status.error
            if not status.pending:
                break
            assert world.primary_scene.equal(first) and menu._request_id == request
            times.append(monotonic())
            if times[-1] - times[0] > 60:
                raise TimeoutError("ColdRelay did not finish loading")
            if self.mode == "shader-cancel" and self.shader_marker.exists():
                self.request_quit()
                return
            if self.loaded.is_set() and self.mode in ("cancel", "lighting"):
                assert not self.lighting_finished.is_set()
                self.request_quit()
                return
            if self.loaded.is_set() and self.mode == "barrier" and not self.resume.is_set():
                with patch.object(menu, "back", wraps=menu.back) as back:
                    press(self.window, 27)
                    self.frame()
                    back.assert_called_once()
                assert menu._destination == index
                samples = set()
                for _ in range(36):
                    self.frame()
                    assert world.primary_scene.equal(first) and menu._request_id == request
                    samples.add(hash(self.pixels()))
                    if len(samples) >= 3:
                        break
                assert len(samples) >= 3, "loading indicator did not animate"
                print("SMOKE distinct frames", len(samples), "Escape delivered", flush=True)
                self.resume.set()

        status = world.scene_load_status
        assert status.transition == SceneTransitionState.SUCCEEDED, status.error
        assert self.scene_name == MISSION and world.primary_scene.equal(self.scene)
        assert menu.visited == {index} and menu._request_id is None
        assert len(self._engine.runtime_scenes()) == 2
        assert scene_render_state(self.scene).has_sky_visibility
        assert self.scene.count_components_of_type("UnknownComponent") == 0
        assert self.viewport and self._input_manager
        assert len(times) > 1, "no menu frames while pending"
        print("SMOKE switched", self.scene_name, self.scene.entity_count(), "menu frames", len(times) - 1, flush=True)
        if self.mode == "cold":
            print("SMOKE max menu interval ms", round(max(np.diff(times)) * 1000, 2),
                  "switch frame ms", round((monotonic() - times[-1]) * 1000, 2), flush=True)
        for _ in range(2):
            self.frame()
        pause, = self.scene.get_components_of_type("GameMenuController")
        press(self.window, 27)
        if self.pointer_on_pause:
            pointer_burst(self.window)
        self.frame()
        assert pause._previous_scale is not None
        if self.pointer_on_pause:
            assert pause._ui.document.has_presentation_metrics
            assert not pause._ui.document.pointer_capture
        press(self.window, 27)
        self.frame()
        assert pause._previous_scale is None
        assert world.scene_load_status.id == request
        print("SMOKE mission input pause/resume", flush=True)
        self.request_quit()


def probe_compiler(game):
    """Intercept the real project compiler only for the first fog vertex stage."""
    from termin.shader_runtime import resolve_termin_shaderc

    compiler = resolve_termin_shaderc()
    assert compiler is not None
    with TemporaryDirectory() as root:
        wrapper = Path(root) / "termin_shaderc"
        game.shader_marker = Path(root) / "started"
        wrapper.write_text("""#!/bin/sh
case "$*" in
    *ChronoSquadFog:vertex*)
        if mkdir "$PROBE_ROOT/started" 2>/dev/null; then
            if [ "$PROBE_MODE" = shader-retry ]; then exit 7; fi
            sleep 0.4
        fi ;;
    *ChronoSquadFog:fragment*) touch "$PROBE_ROOT/fragment" ;;
esac
exec "$REAL_TERMIN_SHADERC" "$@"
""")
        wrapper.chmod(0o700)
        with patch.dict(os.environ, TERMIN_SHADERC=str(wrapper), REAL_TERMIN_SHADERC=str(compiler),
                        PROBE_ROOT=root, PROBE_MODE=game.mode):
            result = game.run()
        if game.mode == "shader-cancel":
            assert game.world.scene_load_status.state == SceneLoadState.CANCELLED
            assert game.shader_marker.exists() and not (Path(root) / "fragment").exists()
            print("SMOKE cancelled between shader stages", flush=True)
        return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("--pointer-on-pause", action="store_true")
    parser.add_argument("mode", choices=("cold", "barrier", "retry", "cancel", "lighting",
                                         "shader-retry", "shader-cancel"))
    args = parser.parse_args()
    sync_stdlib(args.project)
    game = MenuProbe(args.project, MENU, width=960, height=540, fullscreen=False)
    assert game._background_scene_loading
    game.mode = args.mode
    game.pointer_on_pause = args.pointer_on_pause
    game.loaded = loaded = Event()
    game.resume = resume = Event()
    game.lighting_finished = lighting_finished = Event()
    if args.mode == "cold":
        return game.run()
    if args.mode in ("shader-retry", "shader-cancel"):
        return probe_compiler(game)

    populate = runtime_scene.populate_runtime_scene
    lighting = runtime_scene.apply_baked_lighting

    def observe_lighting(scene, path):
        if path.name != "ColdRelay.scene":
            return lighting(scene, path)
        loaded.set()
        try:
            return lighting(scene, path)
        finally:
            lighting_finished.set()

    def controlled(scene, document, **kwargs):
        populate(scene, document, **kwargs)
        if document.path.name != "ColdRelay.scene" or loaded.is_set():
            return
        loaded.set()
        if args.mode == "retry":
            raise RuntimeError("controlled failure after ColdRelay population")
        while not resume.wait(.01):
            if kwargs["cancelled"]():
                print("SMOKE worker cancelled", flush=True)
                return

    if args.mode == "lighting":
        hook = patch.object(runtime_scene, "apply_baked_lighting", observe_lighting)
    else:
        hook = patch.object(runtime_scene, "populate_runtime_scene", controlled)
    with hook:
        result = game.run()
    if args.mode in ("cancel", "lighting"):
        if args.mode == "lighting":
            assert lighting_finished.is_set()
        assert game.world.scene_load_status.state == SceneLoadState.CANCELLED
        print("SMOKE cancelled session", flush=True)
    return result


if __name__ == "__main__":
    raise SystemExit(main())

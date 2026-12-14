"""Sequential source Player probe. Run only on a disposable ChronoSquad copy."""

import argparse
import ctypes as C
import json
import sys
import time
from collections import Counter
from contextlib import contextmanager
from pathlib import Path

from termin.engine import SceneKey, SceneMode, SceneRole, create_scene, scene as engine_scene, scene_ext_attached_names
from termin.player import PlayerRuntime
from termin.project_modules.runtime_scene import populate_runtime_scene, read_runtime_scene_document
from termin.stdlib import sync_stdlib

MENU = "Scenes/MainMenu.scene"
MISSION = "Scenes/ColdRelay.scene"


@contextmanager
def stage(name, results, marker):
    calls = Counter()

    def sample(frame, event, arg):
        if event != "call":
            return
        module = frame.f_globals.get("__name__", "")
        if module.startswith(("termin", "chrono", "grass_study")):
            calls[module + "." + frame.f_code.co_qualname] += 1

    print("TRACE", name, flush=True)
    if marker:
        marker(name.encode())
    sys.setprofile(sample)
    try:
        yield
    finally:
        sys.setprofile(None)
        if marker:
            marker(b"off")
        results[name] = dict(sorted(calls.items()))


class Probe(PlayerRuntime):
    def _tick(self):
        from termin.render import scene_render_state

        marker = None
        if args.marker:
            marker = C.CDLL(str(args.marker.resolve())).mark_stage
            marker.argtypes = [C.c_char_p]
            marker.restype = None
        results = {"gil": sys._is_gil_enabled()}
        menu = self.scene
        initial = engine_scene.tc_scene_registry_count()
        scene = None

        def frames(name, count):
            with stage(name, results, marker):
                for _ in range(count):
                    self.last_time = time.perf_counter() - 1 / 60
                    super(Probe, self)._tick()
                    if not self.running or self.scene != menu or menu.get_mode() != SceneMode.PLAY:
                        raise RuntimeError("MainMenu stopped or changed")

        frames("first", 1)
        frames("menu", 4)
        try:
            with stage("load", results, marker):
                document = read_runtime_scene_document(self.project_path, MISSION)
                scene = create_scene(MISSION)
                populate_runtime_scene(scene, document)
            if scene is None or scene.get_mode() != SceneMode.INACTIVE:
                raise RuntimeError("Expected an inactive candidate")
            if engine_scene.tc_scene_registry_count() != initial + 1:
                raise RuntimeError("Standalone scene missing from diagnostics")
            if self._engine.scene_manager.has_scene(SceneKey(MISSION, SceneRole.RUNTIME)):
                raise RuntimeError("Candidate escaped")
            results["candidate"] = {
                "entities": scene.entity_count(),
                "unknown": scene.count_components_of_type("UnknownComponent"),
                "lighting": scene_render_state(scene).has_sky_visibility,
                "extensions": scene_ext_attached_names(scene),
            }
            print("TRACE", results["candidate"], flush=True)
        finally:
            with stage("discard", results, marker):
                if scene is not None:
                    scene.destroy()
        if engine_scene.tc_scene_registry_count() != initial or scene.is_alive():
            raise RuntimeError("Candidate leaked")
        frames("resume", 1)
        if marker:
            marker(b"done")
        args.output.write_text(json.dumps(results, ensure_ascii=False, indent=2) + "\n")
        if not results["candidate"]["entities"] or results["candidate"]["unknown"] or not results["candidate"]["lighting"]:
            raise RuntimeError("Incomplete mission")
        for callback in ("chrono_ui.main_menu.MainMenu.update", "chrono_ui.menu_view.MenuView.render"):
            if results["menu"].get(callback) != 4 or results["resume"].get(callback) != 1:
                raise RuntimeError(f"Incomplete MainMenu trace for {callback}")
        self.request_quit()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--marker", type=Path, help="Optional native stage marker for GDB")
    args = parser.parse_args()
    root = args.project.resolve()
    if not (root / (MISSION + ".lighting")).is_file():
        parser.error("ColdRelay lighting is required")
    sync_stdlib(root)
    raise SystemExit(Probe(root, MENU, width=960, height=540, fullscreen=False).run())

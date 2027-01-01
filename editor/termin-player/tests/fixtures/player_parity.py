"""Game code copied verbatim into the source project and its desktop package."""

import sys
import threading

from termin.display import _viewport_get_input_manager
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.engine import WorldController, require_world_context
from termin.input import InputComponent
from termin.player import active_runtime, request_quit
from termin.project_modules import get_project_modules_runtime
from termin.render import find_render_phase
from termin_assets import get_resource_manager


def record(*parts):
    print("PARITY", *parts, flush=True)


api = get_project_modules_runtime().bind_native_library("parity_native")
api.parity_value.argtypes = []
record("native", api.parity_value())


class ParityDirector(WorldController):
    def start(self, context):
        self.catalog = DefaultResourceManager.instance()
        assert get_resource_manager() is self.catalog
        assert find_render_phase("probe.rim") == 1 << 17
        record("start")
        self.visits = 0
        ParityProbe.created = 0
        sys.setprofile(self.observe_host)

    @staticmethod
    def observe_host(frame, event, arg):
        if event != "call":
            return
        code = frame.f_code
        if code.co_name in {"_tick", "process_pending"} and "/termin/player/" in code.co_filename:
            record("unexpected idle host call", code.co_qualname)

    def stop(self, context):
        sys.setprofile(None)
        record("stop", api.parity_value())


class ParityProbe(InputComponent):
    created = 0

    def __init__(self):
        super().__init__()
        ParityProbe.created += 1
        self.created_in_background = threading.get_ident() != threading.main_thread().ident

    def on_scene_active(self):
        record(
            "active", self.entity.name,
            f"created={ParityProbe.created}", f"background={self.created_in_background}",
        )
        self.frames = 0

    def on_scene_inactive(self):
        record("inactive", self.entity.name)

    def on_key(self, event):
        record("key", self.entity.name, event.viewport.name, event.key, event.action)

    def update(self, dt):
        # Wait for the host to publish the newly activated scene after its zero step.
        self.frames += 1
        if self.frames != 3:
            return

        runtime = active_runtime()
        camera = runtime.camera
        record(
            "frame", self.entity.name, runtime.scene_name,
            f"same_scene={runtime.scene.uuid == self.scene.uuid}", runtime.viewport.name,
            f"camera={camera.entity.name if camera is not None else None}",
            f"dt={runtime.delta_time > 0}",
            f"fps={runtime._engine.target_fps:g}",
            f"software={runtime.window.software_cursor}",
        )
        window = runtime.window
        if self.entity.name == "A" and ParityProbe.created == 1:
            window.register_cursor_image("aim", 8, 8, bytes([255, 0, 0, 255]) * 64, 4, 4)
            for args in (("bad", 1, 1, b"", 0, 0), ("bad", 1, 1, bytes(4), 1, 0)):
                try:
                    window.register_cursor_image(*args)
                except ValueError:
                    continue
                raise AssertionError("Invalid cursor image was accepted")
        window.set_cursor_image("aim" if self.entity.name == "B" else "")
        window.software_cursor = not window.software_cursor
        views = runtime.rendering_manager.topology.viewports(runtime.scene)
        record("input", self.entity.name, *sorted(
            view.name for view in views if _viewport_get_input_manager(*view._viewport_handle())
        ))
        runtime.display.dispatch_key(65, 0, 1, 0)
        runtime.display.dispatch_key(65, 0, 0, 0)

        context = require_world_context(self.scene, "ParityProbe.update")
        assert context.controller.catalog is runtime.resource_manager
        context.controller.visits += 1
        if context.controller.visits == 4:
            request_quit(7)
        elif context.controller.visits == 3:
            if not context.replace_scene("A.scene", "A.scene"):
                record("restart failed")
                request_quit(1)
        else:
            target = "B.scene" if self.entity.name == "A" else "A.scene"
            if not context.transition_to(target):
                record("transition failed", target)
                request_quit(1)

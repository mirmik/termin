"""Game module installed into the temporary source project."""

import os

from termin.input import InputComponent
from termin.geombase import Vec3
from termin.player import active_runtime, request_quit
from termin.render import RenderLifecycleComponent


class RenderCountProbe(RenderLifecycleComponent):
    def __init__(self):
        super().__init__()
        self.draws = 0

    def prepare_render(self, context):
        self.draws += 1
        if os.environ.get("PROBE_TRACE"):
            probe = self.entity.get_component(ControlledProbe)
            print("DRAW", len(probe.updates), *self.entity.transform.global_position, flush=True)


class ControlledProbe(InputComponent):
    def __init__(self):
        super().__init__()
        self.updates = []
        self.fixed = self.late = 0
        self.keys = []
        self.try_recursion = False
        self.rejected = False
        self.quit_next = False

    def on_key(self, event):
        self.keys.append((event.viewport.name, event.key, event.action))

    def fixed_update(self, dt):
        self.fixed += 1

    def late_update(self, dt):
        self.late += 1

    def update(self, dt):
        player = active_runtime()
        self.updates.append((dt, player.delta_time if player else None))
        if self.try_recursion:
            self.try_recursion = False
            try:
                player.step()
            except RuntimeError:
                self.rejected = True
        if player and (self.quit_next or os.environ.get("PROBE_QUIT")):
            request_quit(7)
        if os.environ.get("PROBE_TRACE"):
            if player and len(self.updates) == 4:
                player.camera.entity.transform.set_local_position(Vec3(80, 0, 0))
            print("PROBE", self.entity.name, dt, player.camera.entity.name if player else "-", flush=True)

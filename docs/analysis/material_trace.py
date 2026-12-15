"""Count material operations during fixed-step Player ticks on a disposable project."""

import ctypes
import sys
from pathlib import Path

from termin.player import PlayerRuntime
from termin.stdlib import sync_stdlib

mark = ctypes.CDLL(None).material_frame
mark.argtypes = [ctypes.c_int]
mark.restype = None


class Probe(PlayerRuntime):
    def _sync_surface_size(self):
        super()._sync_surface_size()
        self.delta_time = 1 / 60

    def _tick(self):
        for i in range(120):
            mark(i)
            try:
                super()._tick()
            finally:
                mark(-1)
            if not self.running:
                raise RuntimeError(f"Player stopped during frame {i}")
        print("MEASURED", self.scene_name, i + 1, flush=True)
        self.request_quit()


if __name__ == "__main__":
    root = Path(sys.argv[1]).resolve()
    sync_stdlib(root)
    raise SystemExit(Probe(root, sys.argv[2], width=640, height=360, fullscreen=False).run())

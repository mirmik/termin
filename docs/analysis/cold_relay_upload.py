"""Measure private or device-queued texture uploads with a live menu after CPU preload."""

import argparse
import ctypes as C
import csv
from pathlib import Path
import sys
from time import monotonic

from termin.engine import SceneKey, SceneLoadState, SceneRole, collect_scene_resources, world_context
from termin.materials import TcMaterial
from termin.stdlib import sync_stdlib

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cold_relay_menu import MENU, MISSION, MenuProbe


class UploadProbe(MenuProbe):
    uploading = False

    def _sync_surface_size(self):
        super()._sync_surface_size()
        self.poll = monotonic()
        if self.uploading:
            size = C.c_size_t()
            status = lib.upload_step(self.plan, args.mib << 20, args.micros, C.byref(size))
            self.step_ms = 1000 * (monotonic() - self.poll)
            if status < 0 or size.value > args.mib << 20:
                raise RuntimeError("Upload step failed or exceeded byte limit")
            self.uploading = not status
            self.sent = size.value

    def _present(self):
        before = monotonic()
        super()._present()
        self.present_ms = 1000 * (monotonic() - before)

    def _tick(self):
        for _ in range(5):
            self.frame()
        world = world_context(self.scene)
        if not world.preload_scene(MISSION):
            raise RuntimeError("Failed to request preload")
        deadline = monotonic() + 60
        while world.scene_load_status.pending:
            self.frame()
            if monotonic() > deadline:
                raise TimeoutError("ColdRelay preload")
        if world.scene_load_status.state != SceneLoadState.READY:
            raise RuntimeError(world.scene_load_status.error or "Preload did not reach READY")
        scene = self._engine.scene_manager.get_scene(SceneKey(MISSION, SceneRole.RUNTIME))
        roots = collect_scene_resources(scene)
        ids = sorted(r.uuid.encode() for r in roots if isinstance(r, TcMaterial))
        self.plan = lib.plan_images((C.c_char_p * len(ids))(*ids), len(ids), int(args.queue))
        if not self.plan:
            raise RuntimeError("Failed to select images")
        try:
            for _ in range(10):
                self.frame()
            self.uploading = True
            rows = []
            tail = 0
            start = monotonic()
            while tail < 6:
                previous = self.poll
                self.sent = self.step_ms = 0
                if not self.uploading:
                    tail += 1
                self.frame()
                if self.scene_name != MENU or monotonic() - start > 60:
                    raise RuntimeError("Lost menu or exceeded timeout")
                rows.append([tail, self.sent, self.step_ms, self.present_ms, (self.poll - previous) * 1000])
            with args.csv.open("w") as out:
                writer = csv.writer(out, lineterminator="\n")
                writer.writerow(["tail", "bytes", "step_ms", "present_ms", "poll_gap_ms"])
                writer.writerows(rows)
            print("UPLOAD", len(ids), "materials", len(rows) - tail, "steps", sum(r[1] for r in rows), "bytes")
            if args.verify:
                checked = lib.verify_images(self.plan)
                if checked <= 0:
                    raise RuntimeError("Image verification failed")
                print("Verified", checked, "base levels")
        finally:
            lib.free_images(self.plan)
        self.request_quit()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("library", type=Path)
    parser.add_argument("csv", type=Path)
    parser.add_argument("--mib", type=int, choices=(4, 8, 16, 32), default=16)
    parser.add_argument("--micros", type=int, default=2000, help="CPU budget per frame, 0 to disable")
    parser.add_argument("--verify", action="store_true")
    parser.add_argument("--queue", action="store_true", help="use the device upload queue and publish to its cache")
    args = parser.parse_args()
    if args.queue and args.mib != 16:
        parser.error("--queue uses a fixed 16 MiB packet")
    if args.micros < 0:
        parser.error("--micros must be non-negative")
    lib = C.CDLL(str(args.library.resolve()))
    lib.plan_images.argtypes = [C.POINTER(C.c_char_p), C.c_size_t, C.c_int]
    lib.plan_images.restype = C.c_void_p
    lib.upload_step.argtypes = [C.c_void_p, C.c_size_t, C.c_int, C.POINTER(C.c_size_t)]
    lib.verify_images.argtypes = [C.c_void_p]
    lib.free_images.argtypes = [C.c_void_p]
    lib.free_images.restype = None
    sync_stdlib(args.project)
    game = UploadProbe(args.project, MENU, width=960, height=540, fullscreen=False)
    sys.exit(game.run())

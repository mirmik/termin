"""Measure the native PlayerSession with ChronoSquad's local SDL/Wayland helper."""

import argparse
import ctypes
import gc
import math
import statistics
from collections import Counter
from itertools import pairwise
from pathlib import Path
from time import perf_counter


def report(path):
    stamps = {}
    rows = []
    hz = None
    with path.open() as stream:
        for line in stream:
            fields = line.split()
            if line.startswith("ATTACH "):
                hz = int(fields[1])
            elif line.startswith("FRAME "):
                stamps[int(fields[1])] = int(fields[2])
            elif line.startswith("ROW "):
                rows.append(tuple(map(float, fields[1:])))
    if not hz or not rows:
        raise ValueError(f"No Wayland samples in {path}")
    # Discard the opening and the acceleration after each change of direction.
    samples = [r for r in rows if r[1] >= 0 and 0.65 < r[1] % 5 < 4.98]
    pairs = [(a, b) for a, b in pairwise(samples) if b[0] == a[0] + 1]
    periods = Counter()
    for a, b in pairs:
        if a[0] in stamps and b[0] in stamps:
            ms = (stamps[b[0]] - stamps[a[0]]) % (1 << 32)
            periods[round(ms * hz / 1000)] += 1
    if not periods:
        raise ValueError(f"No consecutive compositor timestamps in {path}")
    steps = [math.dist(a[6:], b[6:]) for a, b in pairs]
    print(f"{path}  {hz} Hz  {1 / statistics.mean(r[2] for r in samples):.2f} FPS")
    print("Refresh cycles per interval", dict(sorted(periods.items())))
    print("Missing pairs", len(pairs) - periods.total(), "not ready", sum(not r[5] for r in samples))
    print(f"Max dt {1000 * max(r[2] for r in samples):.2f} ms  camera step {min(steps):.4f}..{max(steps):.4f}")


def run(args):
    from termin.player import PlayerRuntime

    helper = ctypes.CDLL(str(args.helper.resolve()))

    class Probe(PlayerRuntime):
        frame = 0
        pressed = False

        def initialize(self):
            if not super().initialize():
                return False
            import chrono_ui.morning_hud as hud

            hz = helper.attach(self.window.window_id())
            if not hz:
                raise RuntimeError("Cannot attach to the SDL Wayland surface")
            print("ATTACH", hz, self.window.window_size(), self.vsync, flush=True)
            # The host now ticks in C++. Observe one HUD update per game
            # frame without replacing the scheduler or calling present.
            update = hud.MorningHUD.update

            def step(component, dt):
                update(component, dt)
                self.measure(dt)

            hud.MorningHUD.update = step
            self.start = perf_counter()
            gc.callbacks.append(self.collection)
            return True

        def collection(self, kind, info):
            if kind == "start":
                self.gc_start = perf_counter()
            elif perf_counter() - self.gc_start > 0.001:
                print("GC", self.frame, perf_counter() - self.gc_start, flush=True)

        def measure(self, dt):
            self.frame += 1
            elapsed = perf_counter() - self.start - 5
            if self.frame == 20 and not helper.skip_opening():
                raise RuntimeError("Cannot send Space to the player")
            if self.frame < 12:
                return
            ready = self.window.presentable
            if ready and not helper.stamp(self.frame):
                raise RuntimeError("Cannot request a Wayland frame callback")
            p = self.camera.entity.transform.global_position
            # Keep the old probe's column order. Present duration is unavailable.
            print("ROW", self.frame, elapsed, dt, perf_counter(), 0, int(ready), p.x, p.y, p.z, flush=True)
            if elapsed < 0:
                return
            sweep, t = divmod(elapsed, 5)
            if not args.idle:
                w, h = self.window.window_size()
                x = round(w * (0.32 + 0.072 * (5 - t if sweep % 2 else t)))
                change = 1 if not self.pressed else -1 if elapsed >= args.seconds else 0
                if not helper.drag(x, h // 2, change):
                    raise RuntimeError("Cannot send the drag event to the player")
                self.pressed = True
            if elapsed >= args.seconds:
                self.request_quit()

    player = Probe(Path.cwd(), "Scenes/ColdRelay.scene", fullscreen=True, monitor_index=args.monitor)
    player.vsync = not args.no_vsync
    player.target_fps = args.fps
    return player.run()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--helper", type=Path)
    mode.add_argument("--report", nargs="+", type=Path)
    parser.add_argument("--monitor", type=int, default=0)
    parser.add_argument("--seconds", type=float, default=20)
    parser.add_argument("--fps", type=float, default=60)
    parser.add_argument("--no-vsync", action="store_true")
    parser.add_argument("--idle", action="store_true")
    options = parser.parse_args()
    if options.report:
        for log in options.report:
            report(log)
    else:
        raise SystemExit(run(options))

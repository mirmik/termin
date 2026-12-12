"""Игровые вызовы и время расчёта. Запускать через termin python."""

import json
from pathlib import Path
import tempfile

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.player import HeadlessRuntime, active_runtime, request_quit
from termin.scene import PythonComponent, publish_python_components


class LampWatch(PythonComponent):
    def start(self):
        self.steps = 0
        self.calls = 0
        print("lamp start")

    def fixed_update(self, dt):
        self.steps += 1

    def update(self, dt):
        self.calls += 1
        host = active_runtime()
        outer = host.frames if isinstance(host, HeadlessRuntime) else "-"
        print(f"lamp update {self.calls}  dt={dt:.3f}  fixed={self.steps}  done={outer}")
        if self.calls == 3:
            request_quit(7)

    def late_update(self, dt):
        print(f"lamp late {self.calls}")


def measure(root):
    lamp = {
        "name": "Beacon5",
        "uuid": "e07e9149-255c-4c79-aba7-572f2b77f77a",
        "components": [{"type": "LampWatch", "data": {}}],
    }
    data = {"scene": {"entities": [lamp]}}
    (root / "Port.scene").write_text(json.dumps(data), encoding="utf-8")
    run = HeadlessRuntime(
        root, "Port.scene", load_assets=False, load_modules=False,
        manage_bootstrap=False,
    )
    try:
        for count in (0, 1, 5):
            print(f"run_frames({count})")
            print(run.run_frames(count, dt=0.125))
    finally:
        run.shutdown()


if __name__ == "__main__":
    bootstrap_player()
    try:
        publish_python_components([LampWatch], owner="clock-example")
        with tempfile.TemporaryDirectory() as work:
            measure(Path(work))
    finally:
        shutdown_player()

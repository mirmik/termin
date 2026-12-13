"""Run in the repository root under xvfb-run. Use a new directory for each run."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import time


def record(output, mode):
    if "xvfb-run." not in os.environ.get("XAUTHORITY", ""):
        raise RuntimeError("Run under xvfb-run on a private display")
    output = output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    observer = output / "observer"
    source = Path(__file__).with_name("observer.cpp")
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
                    str(source), "-o", str(observer), "-lX11", "-lpng"], check=True)
    env = os.environ.copy()
    for name in ("WAYLAND_DISPLAY", "WAYLAND_SOCKET", "DBUS_SESSION_BUS_ADDRESS"):
        env.pop(name, None)
    env.update(SDL_VIDEODRIVER="x11", SDL_VIDEO_DRIVER="x11", TERMIN_BACKEND="vulkan")
    icd, = Path("/usr/share/vulkan/icd.d").glob("lvp_icd*.json")
    env.update(VK_ICD_FILENAMES=str(icd), VK_DRIVER_FILES=str(icd))
    cmd = ["task", "smoke:present-order", "--", "--mode", mode, "--fps", "45",
           "--seconds", "7", "--output", str(output / "send")]
    with subprocess.Popen(cmd, env=env) as sender:
        ready = output / "send.ready"
        deadline = time.monotonic() + 40
        while not ready.is_file() and sender.poll() is None and time.monotonic() < deadline:
            time.sleep(0.005)
        if not ready.is_file():
            raise RuntimeError("The sender did not produce send.ready")
        with (output / "window.csv").open("w") as stream:
            subprocess.run([str(observer)], env=env, cwd=output, stdout=stream, check=True, timeout=10)
        sender.wait(timeout=10)
        if sender.returncode:
            raise RuntimeError(f"Sender exited with code {sender.returncode}")
    print(json.loads(ready.read_text(encoding="utf-8")))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("mode", choices=["vsync", "immediate"])
    args = parser.parse_args()
    record(args.directory, args.mode)

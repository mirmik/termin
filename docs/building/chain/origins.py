"""On Linux, import each installed SDK extension in a fresh SDK process."""

from ctypes.util import dllist
from importlib import import_module
import json
import os
from pathlib import Path
import subprocess
import sys


SDK = Path(sys.executable).resolve().parents[1]


def probe(name):
    module = import_module(name)
    source = Path(module.__file__).resolve()
    if not source.is_relative_to(SDK):
        raise ImportError(f"{name} imported from outside SDK: {source}")

    names = {path.name for path in (SDK / "lib").glob("*.so*")}
    libraries = {path.resolve() for path in map(Path, dllist()) if path.name in names}
    foreign = sorted(str(path) for path in libraries if not path.is_relative_to(SDK))
    if foreign:
        raise ImportError(f"Libraries from outside SDK: {foreign}")
    print(f"{name}: {len(libraries)} SDK libraries")


def inspect():
    manifest = json.loads((SDK / "termin-artifacts.json").read_bytes())
    modules = [entry["extension"] for entry in manifest["artifacts"]]
    environment = os.environ.copy()
    environment.pop("LD_LIBRARY_PATH", None)
    failed = []
    for name in modules:
        result = subprocess.run(
            [sys.executable, "-I", str(Path(__file__).resolve()), name],
            cwd=SDK, env=environment,
        )
        if result.returncode:
            failed.append(name)
    print(f"OK: {len(modules) - len(failed)} / {len(modules)}")
    if failed:
        raise SystemExit("Failed: " + ", ".join(failed))


if __name__ == "__main__":
    if sys.platform != "linux":
        raise SystemExit("The ELF probe requires Linux.")
    if sys.argv[1:]:
        probe(sys.argv[1])
    else:
        inspect()

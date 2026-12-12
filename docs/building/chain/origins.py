"""On Linux, open installed extensions separately and check the library origins."""

import argparse
from ctypes.util import dllist
from importlib import import_module, metadata
import json
import os
from pathlib import Path
import subprocess
import sys
import sysconfig


def probe(name, sdk, external):
    module = import_module(name)
    source = Path(module.__file__).resolve()
    owner = Path(sys.prefix).resolve() if external else sdk
    if not source.is_relative_to(owner):
        raise ImportError(f"{name} imported from outside {owner}: {source}")

    names = {path.name for path in (sdk / "lib").glob("*.so*")}
    if external:
        # A venv can use the host's own CPython shared library.
        names = {name for name in names if not name.startswith("libpython")}
    libraries = {path.resolve() for path in map(Path, dllist()) if path.name in names}
    foreign = sorted(str(path) for path in libraries if not path.is_relative_to(sdk))
    if foreign:
        raise ImportError(f"Libraries from outside SDK: {foreign}")
    print(f"{name}: {len(libraries)} SDK libraries")


def inspect(sdk, external):
    manifest = json.loads((sdk / "termin-artifacts.json").read_bytes())
    if sysconfig.get_config_var("SOABI") != manifest["python_abi"]["soabi"]:
        raise SystemExit("The interpreter and the selected SDK have different Python ABIs.")
    environment = os.environ.copy()
    entries = manifest["artifacts"]
    if external:
        # In a partial installation, check only the distributions that pip installed.
        present = {d.name for d in metadata.distributions()}
        entries = [entry for entry in entries if entry.get("distribution") in present]
        environment["TERMIN_SDK"] = str(sdk)
    else:
        environment.pop("LD_LIBRARY_PATH", None)
    if not entries:
        raise SystemExit("No matching native extensions installed.")

    command = [sys.executable, "-I", str(Path(__file__).resolve())]
    if external:
        command.extend(["--sdk", str(sdk)])
    failed = []
    for entry in entries:
        name = entry["extension"]
        result = subprocess.run([*command, name], cwd=sdk, env=environment)
        if result.returncode:
            failed.append(name)
    print(f"OK: {len(entries) - len(failed)} / {len(entries)}")
    if failed:
        raise SystemExit("Failed: " + ", ".join(failed))


if __name__ == "__main__":
    if sys.platform != "linux":
        raise SystemExit("The ELF probe requires Linux.")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, help="Test wheels in external Python against this SDK.")
    parser.add_argument("name", nargs="?", help="Import only this module in the current process.")
    args = parser.parse_args()
    external = args.sdk is not None
    sdk = args.sdk.resolve() if external else Path(sys.executable).resolve().parents[1]
    if external:
        os.environ["TERMIN_SDK"] = str(sdk)
    if args.name:
        probe(args.name, sdk, external)
    else:
        inspect(sdk, external)

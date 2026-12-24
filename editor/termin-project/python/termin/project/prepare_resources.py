"""Run an opt-in resource generator for a trusted source project."""

import json
from pathlib import Path
import subprocess
import sys


class ResourcePreparationError(RuntimeError):
    def __init__(self, message: str, exit_code: int = 1) -> None:
        super().__init__(message)
        self.exit_code = exit_code


# The isolated SDK interpreter does not put cwd on sys.path, even with -m.
# Keep the project import path and the generator's __main__ in the child.
_RUN_MODULE = """
import os
import runpy
import sys

sys.path.insert(0, os.getcwd())
runpy.run_module(sys.argv.pop(1), run_name="__main__", alter_sys=True)
"""


def prepare_project_resources(project_root: Path) -> None:
    """Run the configured module once, inheriting stdout and stderr."""
    root = project_root.resolve()
    path = root / "project_settings" / "prepare_resources.json"
    try:
        settings = json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError as exc:
        if not path.is_symlink():
            return
        raise ResourcePreparationError(f"Broken resource settings link {path}: {exc}") from exc
    except (OSError, ValueError) as exc:
        raise ResourcePreparationError(f"Cannot read {path}: {exc}") from exc

    if not isinstance(settings, dict) or set(settings) != {"module"}:
        raise ResourcePreparationError(f'{path}: expected an object with only a "module" field')
    module = settings["module"]
    if not isinstance(module, str) or not all(part.isidentifier() for part in module.split(".")):
        raise ResourcePreparationError(f"{path}: invalid Python module name {module!r}")

    label = f"Resource generator {module!r} for {root}"
    try:
        result = subprocess.run([sys.executable, "-I", "-c", _RUN_MODULE, module], cwd=root)
    except OSError as exc:
        raise ResourcePreparationError(f"{label} failed to start: {exc}") from exc
    if result.returncode < 0:
        signal = -result.returncode
        raise ResourcePreparationError(f"{label} terminated by signal {signal}", 128 + signal)
    if result.returncode:
        raise ResourcePreparationError(f"{label} exited with code {result.returncode}", result.returncode)

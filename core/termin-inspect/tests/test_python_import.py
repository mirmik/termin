import os
import subprocess
import sys
from pathlib import Path


def test_import_termin_inspect_without_ld_library_path(tmp_path: Path) -> None:
    sdk_root = Path(os.environ["TERMIN_SDK"]).resolve()
    env = os.environ.copy()
    env.pop("LD_LIBRARY_PATH", None)
    env.pop("TERMIN_PYTHON_OVERLAY", None)

    result = subprocess.run(
        [
            sys.executable,
            "-I",
            "-c",
            "import termin.inspect, termin.inspect._inspect_native; "
            "print(termin.inspect.InspectRegistry.__name__); "
            "print(termin.inspect.__file__); "
            "print(termin.inspect._inspect_native.__file__)",
        ],
        cwd=tmp_path,
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )

    assert result.returncode == 0, result.stderr
    name, package, extension = result.stdout.splitlines()
    assert name == "InspectRegistry"
    assert Path(package).resolve().is_relative_to(sdk_root)
    assert Path(extension).resolve().is_relative_to(sdk_root)

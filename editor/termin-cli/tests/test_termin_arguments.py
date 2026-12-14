import json
import os
from pathlib import Path
import subprocess


SDK_BIN = Path(__file__).resolve().parents[3] / "sdk" / "bin"
TERMIN = SDK_BIN / ("termin.exe" if os.name == "nt" else "termin")


def test_python_child_receives_exact_arguments(tmp_path):
    probe = tmp_path / "argv.py"
    probe.write_text("import json, sys\nprint(json.dumps(sys.argv[1:]))\n", encoding="utf-8")
    args = [
        "--", "", "Desk Monitor", "a\tb", "--profiles=build profiles=custom.json",
        'literal "quotes"', r'backslash\"quote', r'two\\"quote', "path with spaces\\", "",
    ]
    result = subprocess.run(
        [str(TERMIN), "python", str(probe), *args],
        check=True, capture_output=True, text=True,
    )
    assert json.loads(result.stdout) == args

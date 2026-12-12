import os
from pathlib import Path
import subprocess
import sys

from termin_build import relocated_sdk_smoke


def test_relocated_sdk_script_uses_checkout_tools_and_forwards_paths(tmp_path):
    scripts = Path(__file__).resolve().parents[3] / "scripts"
    if os.name == "nt":
        command = [
            "powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
            "-File", str(scripts / "smoke-relocated-sdk.ps1"),
        ]
    else:
        command = [str(scripts / "smoke-relocated-sdk")]
    source = tmp_path / "empty sdk"
    destination = tmp_path / "existing sdk"
    env = os.environ.copy()
    env.pop("PYTHONPATH", None)
    env["PYTHON_BIN"] = sys.executable
    env["SDK_PREFIX"] = str(source)
    destination.mkdir()

    def run_script():
        result = subprocess.run(
            [*command, "--destination-root", str(destination)],
            cwd=tmp_path,
            env=env,
            capture_output=True,
            text=True,
        )
        assert result.returncode != 0
        return result.stderr

    assert f"SDK root does not exist: {source.resolve()}" in run_script()
    source.mkdir()
    assert f"relocation destination already exists: {destination.resolve()}" in run_script()


def test_relocated_sdk_smoke_rejects_missing_sdk(tmp_path, capsys):
    result = relocated_sdk_smoke.relocated_sdk_smoke(tmp_path / "missing")

    assert result == 1
    assert "SDK root does not exist" in capsys.readouterr().err


def test_relocated_sdk_smoke_copies_before_verification(tmp_path, monkeypatch):
    source = tmp_path / "source-sdk"
    destination = tmp_path / "relocated-sdk"
    source.mkdir()
    (source / "marker").write_text("sdk", encoding="utf-8")
    verified = []

    def verify(path: Path) -> int:
        verified.append(path)
        assert (path / "marker").read_text(encoding="utf-8") == "sdk"
        return 0

    monkeypatch.setattr(relocated_sdk_smoke, "verify_relocated_sdk", verify)

    result = relocated_sdk_smoke.relocated_sdk_smoke(
        source,
        destination_root=destination,
    )

    assert result == 0
    assert verified == [destination.resolve()]


def test_relocated_sdk_smoke_refuses_existing_destination(tmp_path, capsys):
    source = tmp_path / "source-sdk"
    destination = tmp_path / "existing"
    source.mkdir()
    destination.mkdir()

    result = relocated_sdk_smoke.relocated_sdk_smoke(
        source,
        destination_root=destination,
    )

    assert result == 1
    assert "destination already exists" in capsys.readouterr().err

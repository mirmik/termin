"""Direct native stages must use the same product paths as the SDK builder."""

import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

from termin_build.sdk_profiles import load_sdk_profiles


ROOT = Path(__file__).resolve().parents[3]


@pytest.mark.parametrize("stage", ["cpp", "bindings"])
@pytest.mark.parametrize("shell", ["bash", "pwsh"])
@pytest.mark.parametrize("profile", ["full", "core", "graphics"])
def test_direct_stage_defaults_and_dry_run(tmp_path, stage, shell, profile):
    if shell == "bash":
        if os.name == "nt" or not shutil.which("bash"):
            pytest.skip("requires a POSIX shell")
        command = ["bash", str(ROOT / "scripts/build" / f"{stage}.sh")]
    else:
        pwsh = shutil.which("pwsh") or shutil.which("powershell")
        if not pwsh:
            pytest.skip("requires PowerShell")
        command = [
            pwsh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
            str(ROOT / "scripts/build" / f"{stage}.ps1"),
        ]
    env = os.environ.copy()
    for name in ("SDK_PREFIX", "BUILD_DIR", "TERMIN_SDK_PROFILE", "PYTHON_EXECUTABLE"):
        env.pop(name, None)
    env["PYTHON_BIN"] = sys.executable
    recipe = load_sdk_profiles(ROOT).profile(profile)
    suffix = "-" + recipe.build_directory_suffix if recipe.build_directory_suffix else ""

    def plan(*options):
        result = subprocess.run(
            [*command, f"--profile={profile}", "--dry-run", *options],
            cwd=tmp_path, env=env, capture_output=True, text=True,
        )
        assert result.returncode == 0, result.stderr + result.stdout
        fields = {}
        for line in result.stdout.splitlines():
            key, _, value = line.partition(":")
            fields[key] = value.strip()
        assert fields["SDK profile"] == profile
        return Path(fields["SDK prefix"]), Path(fields["Build dir"])

    assert plan() == (ROOT / recipe.sdk_prefix, ROOT / "build" / f"Release{suffix}")
    prefix = tmp_path / "custom SDK"
    build = tmp_path / "test build"
    build.mkdir()
    marker = build / "marker"
    marker.write_text("unchanged", encoding="utf-8")
    env["SDK_PREFIX"] = str(prefix)
    assert plan("--debug") == (prefix, ROOT / "build" / f"Debug{suffix}")
    env["BUILD_DIR"] = str(build)
    assert plan("--clean") == (prefix, build)
    assert marker.read_text(encoding="utf-8") == "unchanged"
    assert not prefix.exists()


def test_sdk_powershell_help_does_not_change_permissions_or_launch_apps(tmp_path):
    pwsh = shutil.which("pwsh") or shutil.which("powershell")
    if not pwsh:
        pytest.skip("requires PowerShell")
    sdk = tmp_path / "empty installation"
    result = subprocess.run(
        [pwsh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
         str(ROOT / "scripts/build/sdk.ps1"), "--help"],
        cwd=tmp_path, env={**os.environ, "PYTHON_BIN": sys.executable, "SDK_PREFIX": str(sdk)},
        capture_output=True, text=True,
    )
    assert result.returncode == 0, result.stderr + result.stdout
    assert "--profile" in result.stdout
    assert not sdk.exists()

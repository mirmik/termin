"""Startup failures in the installed desktop host, before any window is created.

The successful scene lifecycle and shutdown are exercised by test_player_process_parity.
"""

import json
import os
from pathlib import Path
import subprocess

import pytest


CONTROLLER = {"module": "game", "type": "Director"}


@pytest.fixture
def sdk():
    return Path(os.environ["TERMIN_SDK"]).resolve()


@pytest.fixture
def reject(tmp_path, sdk):
    capabilities = json.loads((sdk / "termin-sdk-capabilities.json").read_text(encoding="utf-8"))
    if not capabilities["platforms"]["desktop"]["player"]:
        pytest.skip("This SDK has no standalone SDL player")
    player = sdk / capabilities["tools"]["termin_player"]

    # This package has a valid header but no scenes. Opening it before the module
    # closure is ready would mask the module error with an unrelated content error.
    package = tmp_path / "package"
    package.mkdir()
    (package / "manifest.json").write_text(json.dumps({
        "version": 4, "target_requirements": {"backends": ["vulkan"]}, "world_controller": CONTROLLER,
    }), encoding="utf-8")
    app = tmp_path / "app.json"

    def run(reason, *, version=2, **runtime):
        app.write_text(json.dumps({
            "version": version, "format": "termin.desktop_bundle", "package": {},
            "runtime": {"backends": ["vulkan"], **runtime},
        }), encoding="utf-8")
        result = subprocess.run(
            [player, "--app", app], cwd=tmp_path, capture_output=True, text=True, timeout=30,
            env=dict(os.environ, TERMIN_PLAYER_MCP="0", TERMIN_BACKEND="vulkan", SDL_VIDEODRIVER="invalid"),
        )
        assert result.returncode == 1, result.stdout + result.stderr
        assert reason in result.stderr, result.stderr

    return run


def test_packaged_manifest_requires_matching_world_controller_metadata(reject):
    reject("app manifest requires schema version 2", version=1)
    reject("runtime.world_controller must be explicitly defined")
    reject("runtime.world_controller does not match package manifest", world_controller=None)


def test_packaged_manifest_rejects_malformed_render_phases(reject):
    reject("runtime.render_phase_names must contain 48 strings", render_phase_names=["rim"])
    reject("invalid runtime.render_phase_names[1]", render_phase_names=["", "bad name", *([""] * 46)])


def test_packaged_module_failures_abort_before_package_loading(tmp_path, sdk, reject):
    # Reuse the bundled interpreter without exporting a game or copying the SDK.
    runtime = "python" if os.name == "nt" else "lib"
    try:
        (tmp_path / runtime).symlink_to(sdk / runtime, target_is_directory=True)
    except OSError as exc:
        if os.name == "nt" and exc.winerror == 1314:
            pytest.skip("Creating the Python runtime link requires Windows symlink privileges")
        raise

    reject("requires packaged owner module 'game'", world_controller=CONTROLLER)
    options = {"world_controller": CONTROLLER, "modules": {"enabled": True}}
    modules = tmp_path / "package" / "modules"
    reject("their directory is missing", **options)
    modules.mkdir()
    reject("their manifest is missing", **options)
    (modules / "modules.json").write_text("{}", encoding="utf-8")
    descriptor = modules / "game.pymodule"
    descriptor.write_text("invalid descriptor", encoding="utf-8")
    reject("failed to discover bundled project modules", **options)
    descriptor.write_text("name: game\npackages: [termin_missing_package_probe]", encoding="utf-8")
    reject("failed to load bundled project module closure", **options)

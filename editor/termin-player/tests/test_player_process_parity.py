"""Compare game-visible behavior in SDK play and a relocated desktop build."""

import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys

import pytest

from termin.project import make_default_scene


def _write_project(project: Path, *, background: bool, target_fps: int) -> None:
    (project / "probe").mkdir(parents=True)
    shutil.copytree(Path(__file__).parent / "fixtures" / "player_parity_native", project / "native")
    (project / "Probe.terminproj").write_text('{"name":"Probe","version":1}')
    (project / "probe.pymodule").write_text(
        "name: probe\ntype: python\nroot: .\npackages: [probe]\ndependencies: [parity_native]\n"
    )
    shutil.copyfile(
        Path(__file__).parent / "fixtures" / "player_parity.py",
        project / "probe" / "__init__.py",
    )
    settings = project / "project_settings"
    settings.mkdir()
    (settings / "project.json").write_text(json.dumps({
        "entry_scene": "A.scene",
        "render_phase_names": ["", "probe.rim", *([""] * 46)],
        "background_scene_loading": background,
        "player_window": {"target_fps": target_fps, "software_cursor": True},
        "application": {"id": "org.example.parity"},
        "world_controller": {"module": "probe", "type": "ParityDirector"},
    }))
    profile = {
        "target": {"kind": "desktop", "os": "linux", "arch": "x86_64"},
        "configuration": "dev",
        "content": {
            "entry_scene": "A.scene",
            "scenes": ["A.scene", "B.scene"],
            "modules": ["probe"],
        },
        "runtime": {"backends": ["vulkan"]},
    }
    (settings / "build_profiles.json").write_text(
        json.dumps({"version": 2, "profiles": {"dev": profile}})
    )
    for name in ("A", "B"):
        data = make_default_scene()
        scene = data["scene"]
        camera = next(e for e in scene["entities"] if e["name"] == "Camera")
        camera["name"] = name
        camera["components"].append({"type": "ParityProbe", "data": {}})
        scene["entities"] = [camera]
        views = scene["extensions"]["render_mount"]["viewport_configs"]
        views[0].update(name=name + "View", input_mode="simple" if name == "A" else "basic")
        for depth, mode in enumerate(("none", "editor"), start=1):
            views.append(dict(views[0], name=name + mode, depth=-depth, input_mode=mode))
        (project / f"{name}.scene").write_text(json.dumps(data))


def _run(command, cwd: Path, env: dict[str, str], expected_code: int) -> list[str]:
    result = subprocess.run(
        ["timeout", "--kill-after=5", "180", *command],
        cwd=cwd,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    assert result.returncode == expected_code, result.stdout
    return [line for line in result.stdout.splitlines() if line.startswith(("PARITY ", "PARITY_NATIVE "))]


def _exercise_player(command, cwd: Path, env: dict[str, str]) -> list[str]:
    # SDL initializes after the world controller. Failure here must unwind the
    # partial session without activating any scene or unloading the module early.
    failed = _run(command, cwd, dict(env, SDL_VIDEODRIVER="parity-invalid"), 1)
    assert failed == [
        "PARITY_NATIVE init", "PARITY native 42", "PARITY start",
        "PARITY stop 42", "PARITY_NATIVE stop",
    ]
    return _run(
        ["xvfb-run", "-a", "-s", "-screen 0 640x480x24 -nolisten tcp", *command],
        cwd, env, 7,
    )


@pytest.mark.full
@pytest.mark.parametrize(("background", "target_fps"), [(False, 0), (True, 60)])
@pytest.mark.skipif(
    sys.platform != "linux" or platform.machine() != "x86_64",
    reason="This test builds and runs a Linux x86_64 desktop package",
)
def test_play_and_relocated_desktop_have_same_game_lifecycle(tmp_path: Path, background: bool, target_fps: int):
    for tool in ("xvfb-run", "Xvfb", "xauth"):
        if not shutil.which(tool):
            pytest.skip(f"Player parity test requires {tool}")
    lavapipe = next(Path("/usr/share/vulkan/icd.d").glob("lvp_icd*.json"), None)
    if lavapipe is None:
        pytest.skip("Player parity test requires Mesa lavapipe")

    project = tmp_path / "Probe"
    _write_project(project, background=background, target_fps=target_fps)
    cli = Path(sys.executable).with_name("termin")
    env = dict(os.environ)
    env.pop("TERMIN_PYTHON_OVERLAY", None)
    env.update(
        XDG_CONFIG_HOME=str(tmp_path / "config"),
        VK_DRIVER_FILES=str(lavapipe),
        VK_ICD_FILENAMES=str(lavapipe),
        TERMIN_BACKEND="vulkan",
        TERMIN_PLAYER_MCP="0",
        SDL_VIDEODRIVER="x11",
    )
    run = [cli, "run", "dev", "--project", project]
    assert not _run([cli, "play", "--set-monitor", "auto"], tmp_path, env, 0)
    assert not _run([*run, "--mode", "project", "--set-monitor", "primary"], tmp_path, env, 0)
    config = tmp_path / "config" / "termin"
    preference = config / "games" / "org.example.parity" / "monitor.json"
    assert json.loads(preference.read_text()) == "primary"
    play = _exercise_player(
        [cli, "play", "--project", project, "--windowed", "-W", "320", "-H", "240"],
        tmp_path, env,
    )
    _run([cli, "build", "dev", "--project", project], tmp_path, env, 0)
    assert not _run([*run, "--set-monitor=cursor"], tmp_path, env, 0)
    assert json.loads(preference.read_text()) == "cursor"
    package = tmp_path / "standalone"
    (project / "dist" / "dev").rename(package)
    project.rename(tmp_path / "unavailable")
    for key in ("TERMIN_SDK", "TERMIN_CORE_SDK", "TERMIN_SHADERC", "TERMIN_SLANGC", "LD_LIBRARY_PATH"):
        env.pop(key, None)
    assert not _run([package / "Probe", "--clear-monitor"], tmp_path, env, 0)
    assert not preference.exists()
    assert json.loads((config / "play-monitor.json").read_text()) == "auto"
    assert not _run([package / "Probe", "--set-monitor", "primary"], tmp_path, env, 0)
    assert not _run([package / "Probe", "--monitor=999"], tmp_path, dict(env, SDL_VIDEODRIVER="dummy"), 2)
    packaged = _exercise_player(
        [package / "Probe", "--windowed", "--width", "320", "--height", "240",
         "--exit-after-frames", "120"],
        tmp_path, env,
    )

    expected = ["PARITY_NATIVE init", "PARITY native 42", "PARITY start"]
    # B is first constructed at the transition. Returning to A reuses the
    # original instance. Restarting A must construct a third probe and rebind input.
    for name, created, software in (("A", 1, True), ("B", 2, False), ("A", 2, True), ("A", 3, False)):
        expected.extend([
            f"PARITY active {name} created={created} background={background and (name == 'B' or created == 3)}",
            f"PARITY frame {name} {name}.scene same_scene=True {name}View camera={name} dt=True "
            f"fps={target_fps} software={software}",
            f"PARITY input {name} {name}View",
            f"PARITY key {name} {name}View 65 1",
            f"PARITY key {name} {name}View 65 0",
            f"PARITY inactive {name}",
        ])
    expected.extend(["PARITY stop 42", "PARITY_NATIVE stop"])
    assert play == expected
    assert packaged == play
    assert json.loads(preference.read_text()) == "primary"

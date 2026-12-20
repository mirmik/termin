import os
import sys
import types
from pathlib import Path

import pytest

from termin.player import runtime as player_runtime
from termin.player.runtime import PlayerRuntime
from termin import shader_runtime


def _fake_executable(path: Path) -> Path:
    path.write_text("#!/bin/sh\n", encoding="utf-8")
    path.chmod(0o755)
    return path


def test_project_shader_runtime_configures_project_cache(monkeypatch, tmp_path: Path):
    project_root = tmp_path / "project"
    project_root.mkdir()
    compiler = _fake_executable(tmp_path / "termin_shaderc")
    slangc = _fake_executable(tmp_path / "slangc")
    calls: list[dict] = []

    render_engine = types.SimpleNamespace(
        configure_shader_artifacts=lambda **kwargs: calls.append(kwargs)
    )
    monkeypatch.setattr(shader_runtime, "resolve_termin_shaderc", lambda _anchor=None: compiler)
    monkeypatch.setattr(shader_runtime, "resolve_slangc", lambda _anchor=None: slangc)
    monkeypatch.delenv("TERMIN_SLANGC", raising=False)

    assert shader_runtime.configure_project_shader_runtime(
        project_root,
        label="test player",
        render_engine=render_engine,
    )

    assert calls == [
        {
            "artifact_root": str(project_root / ".termin" / "shader-artifacts"),
            "cache_root": str(project_root / ".termin" / "shader-cache"),
            "compiler_path": str(compiler),
            "dev_compile_enabled": True,
        }
    ]
    assert Path(os.environ["TERMIN_SLANGC"]) == slangc
    assert (project_root / ".termin" / "shader-artifacts").is_dir()
    assert (project_root / ".termin" / "shader-cache").is_dir()


def test_player_source_runtime_requires_project_shader_runtime(monkeypatch, tmp_path: Path):
    calls: list[Path] = []

    expected_render_engine = object()

    def fake_configure(project_root: Path, *, label: str, render_engine: object) -> bool:
        assert label == "source player"
        assert render_engine is expected_render_engine
        calls.append(project_root)
        return True

    monkeypatch.setattr("termin.shader_runtime.configure_project_shader_runtime", fake_configure)

    runtime = PlayerRuntime(project_path=tmp_path, scene_name="scene.scene")
    runtime._engine = types.SimpleNamespace(
        rendering_manager=types.SimpleNamespace(render_engine=expected_render_engine)
    )

    assert runtime._configure_shader_runtime()
    assert calls == [tmp_path]


def test_player_backend_default_uses_d3d11_on_windows(monkeypatch, tmp_path: Path):
    logs: list[str] = []
    fake_tcbase = types.ModuleType("termin.base")
    fake_tcbase.log = types.SimpleNamespace(info=logs.append)
    monkeypatch.setitem(sys.modules, "termin.base", fake_tcbase)
    monkeypatch.delenv("TERMIN_BACKEND", raising=False)
    monkeypatch.setattr(player_runtime.sys, "platform", "win32")

    runtime = PlayerRuntime(project_path=tmp_path, scene_name="scene.scene")
    runtime._configure_backend_default()

    assert os.environ["TERMIN_BACKEND"] == "d3d11"
    assert logs == ["[PlayerRuntime] TERMIN_BACKEND not set; using d3d11 for standalone player"]


def test_player_backend_default_uses_vulkan_off_windows(monkeypatch, tmp_path: Path):
    logs: list[str] = []
    fake_tcbase = types.ModuleType("termin.base")
    fake_tcbase.log = types.SimpleNamespace(info=logs.append)
    monkeypatch.setitem(sys.modules, "termin.base", fake_tcbase)
    monkeypatch.delenv("TERMIN_BACKEND", raising=False)
    monkeypatch.setattr(player_runtime.sys, "platform", "linux")

    runtime = PlayerRuntime(project_path=tmp_path, scene_name="scene.scene")
    runtime._configure_backend_default()

    assert os.environ["TERMIN_BACKEND"] == "vulkan"
    assert logs == ["[PlayerRuntime] TERMIN_BACKEND not set; using vulkan for standalone player"]


def test_player_backend_default_keeps_explicit_backend(monkeypatch, tmp_path: Path):
    logs: list[str] = []
    fake_tcbase = types.ModuleType("termin.base")
    fake_tcbase.log = types.SimpleNamespace(info=logs.append)
    monkeypatch.setitem(sys.modules, "termin.base", fake_tcbase)
    monkeypatch.setenv("TERMIN_BACKEND", "opengl")
    monkeypatch.setattr(player_runtime.sys, "platform", "win32")

    runtime = PlayerRuntime(project_path=tmp_path, scene_name="scene.scene")
    runtime._configure_backend_default()

    assert os.environ["TERMIN_BACKEND"] == "opengl"
    assert logs == ["[PlayerRuntime] Using TERMIN_BACKEND=opengl"]


def test_player_runtime_uses_project_window_settings(tmp_path: Path):
    settings_path = tmp_path / "project_settings" / "project.json"
    settings_path.parent.mkdir()
    settings_path.write_text(
        '{"player_window": {"width": 1440, "height": 810, "fullscreen": false, "vsync": false}}',
        encoding="utf-8",
    )

    runtime = PlayerRuntime(project_path=tmp_path, scene_name="scene.scene")

    assert runtime.width == 1440
    assert runtime.height == 810
    assert runtime.fullscreen is False
    assert runtime.vsync is False


def test_player_runtime_explicit_window_args_override_project_settings(tmp_path: Path):
    settings_path = tmp_path / "project_settings" / "project.json"
    settings_path.parent.mkdir()
    settings_path.write_text(
        '{"player_window": {"width": 1440, "height": 810, "fullscreen": false, "vsync": false, "target_fps": 90}}',
        encoding="utf-8",
    )

    runtime = PlayerRuntime(
        project_path=tmp_path,
        scene_name="scene.scene",
        width=800,
        height=600,
        fullscreen=True,
    )

    assert runtime.width == 800
    assert runtime.height == 600
    assert runtime.fullscreen is True
    assert runtime.vsync is False
    assert runtime.target_fps == 90


def test_player_runtime_old_project_window_settings_default_to_vsync(tmp_path: Path):
    settings_path = tmp_path / "project_settings" / "project.json"
    settings_path.parent.mkdir()
    settings_path.write_text(
        '{"player_window": {"width": 1024, "height": 576, "fullscreen": false}}',
        encoding="utf-8",
    )

    runtime = PlayerRuntime(project_path=tmp_path, scene_name="scene.scene")

    assert runtime.vsync is True
    assert runtime.target_fps == 0


def test_python_player_cli_exposes_source_modes_only(monkeypatch, capsys) -> None:
    from termin.player import __main__ as player_main

    monkeypatch.setattr(sys, "argv", ["termin.player", "--help"])
    with pytest.raises(SystemExit) as exit_info:
        player_main.main()

    assert exit_info.value.code == 0
    help_text = capsys.readouterr().out
    assert "--bundle" not in help_text
    assert "--app" not in help_text
    assert "--headless" in help_text
    assert "--no-stdlib-sync" in help_text


def _run_headless_player_cli(
    monkeypatch,
    tmp_path: Path,
    *extra_args: str,
) -> None:
    from termin import player
    from termin.player import __main__ as player_main

    (tmp_path / "Main.scene").write_text('{"scene": {"entities": []}}', encoding="utf-8")
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "termin.player",
            str(tmp_path),
            "--scene",
            "Main.scene",
            "--headless",
            "--frames",
            "0",
            "--no-assets",
            "--no-modules",
            *extra_args,
        ],
    )
    monkeypatch.setattr(
        player,
        "run_headless_project",
        lambda **_kwargs: types.SimpleNamespace(exit_code=0),
    )

    player_main.main()


@pytest.mark.parametrize("options", [
    ["--mcp"], ["--mcp-host", "127.0.0.1"], ["--mcp-port", "0"],
    ["--mcp-token", "example"], ["--mcp-session-file", "session.json"],
])
def test_python_player_rejects_mcp_in_headless_mode_before_sync(
    monkeypatch, tmp_path: Path, capsys, options,
) -> None:
    with pytest.raises(SystemExit) as failure:
        _run_headless_player_cli(monkeypatch, tmp_path, *options)

    assert failure.value.code == 2
    assert "MCP" in capsys.readouterr().err
    assert not (tmp_path / "stdlib").exists()


def test_python_player_cli_syncs_stdlib_before_source_run(monkeypatch, tmp_path: Path) -> None:
    _run_headless_player_cli(monkeypatch, tmp_path)

    for name in ("CookTorrancePBR", "NormalizedPBR"):
        assert (tmp_path / "stdlib" / "materials" / f"{name}.material").is_file()


def test_python_player_cli_can_skip_stdlib_sync(monkeypatch, tmp_path: Path) -> None:
    _run_headless_player_cli(monkeypatch, tmp_path, "--no-stdlib-sync")

    assert not (tmp_path / "stdlib").exists()


def test_python_player_cli_reports_stdlib_sync_failure(
    monkeypatch,
    tmp_path: Path,
    capsys,
) -> None:
    from termin.player import __main__ as player_main

    monkeypatch.setattr(sys, "argv", ["termin.player", str(tmp_path)])

    def fail_sync(_project_path: Path) -> None:
        raise PermissionError("injected read-only project")

    monkeypatch.setattr(player_main, "_sync_project_stdlib", fail_sync)

    with pytest.raises(SystemExit) as exit_info:
        player_main.main()

    assert exit_info.value.code == 1
    assert "Failed to synchronize Termin stdlib" in capsys.readouterr().err

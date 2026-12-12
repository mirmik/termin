import json
import os
import sys
import types

import pytest

from termin.editor import run_editor
from termin.launcher import app as launcher_app
from termin.launcher import recent


def _library_env_value(env):
    if os.name == "nt":
        return env.get("PATH", "")
    return env.get("LD_LIBRARY_PATH", "")


def test_launch_editor_process_spawn_mode(monkeypatch, tmp_path):
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    editor = bin_dir / "termin_editor"
    editor.write_text("", encoding="utf-8")
    project = str(tmp_path / "Project.terminproj")
    calls = []

    def fake_popen(args, env):
        calls.append((args, env))

    monkeypatch.setenv("TERMIN_LAUNCHER_MODE", "spawn")
    monkeypatch.setattr(launcher_app.subprocess, "Popen", fake_popen)

    assert launcher_app._launch_editor_process(str(editor), project) is True

    assert calls
    args, env = calls[0]
    assert args == [str(editor), project]
    assert str(tmp_path / "lib") in _library_env_value(env)


def test_launch_editor_process_exec_mode(monkeypatch, tmp_path):
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    editor = bin_dir / "termin_editor"
    editor.write_text("", encoding="utf-8")
    project = str(tmp_path / "Project.terminproj")
    calls = []
    spawn_calls = []

    def fake_execvpe(file, args, env):
        calls.append((file, args, env))

    def fake_popen(args, env):
        spawn_calls.append((args, env))

    monkeypatch.setenv("TERMIN_LAUNCHER_MODE", "exec")
    monkeypatch.setattr(launcher_app.os, "execvpe", fake_execvpe)
    monkeypatch.setattr(launcher_app.subprocess, "Popen", fake_popen)

    if os.name == "nt":
        assert launcher_app._launch_editor_process(str(editor), project) is True

        assert not calls
        assert spawn_calls
        args, env = spawn_calls[0]
        assert args == [str(editor), project]
        assert str(tmp_path / "lib") in _library_env_value(env)
        return

    assert launcher_app._launch_editor_process(str(editor), project) is False

    assert calls
    file, args, env = calls[0]
    assert file == str(editor)
    assert args == [str(editor), project]
    assert str(tmp_path / "lib") in _library_env_value(env)


@pytest.mark.parametrize("as_directory", [False, True])
def test_explicit_project_goes_to_this_editor_without_a_shared_launch_file(
    tmp_path, monkeypatch, as_directory
):
    explicit = tmp_path / "harbor" / "Port.terminproj"
    explicit.parent.mkdir()
    explicit.write_text("{}", encoding="utf-8")
    stale = tmp_path / "launch_project.json"
    previous = json.dumps({"project": str(tmp_path / "Other.terminproj")})
    stale.write_text(previous, encoding="utf-8")
    monkeypatch.setattr(recent, "CONFIG_DIR", str(tmp_path))
    monkeypatch.setitem(vars(recent), "LAUNCH_PROJECT_FILE", str(stale))
    argument = explicit.parent if as_directory else explicit
    monkeypatch.setattr(sys, "argv", ["termin_editor", str(argument), "--headless"])
    received = []
    frontend = types.ModuleType("termin.editor_native.run_editor")
    frontend.init_editor_native = lambda engine, **kwargs: received.append(kwargs)
    monkeypatch.setitem(sys.modules, frontend.__name__, frontend)

    run_editor.init_editor(object())

    assert stale.read_text(encoding="utf-8") == previous
    assert received[0]["project_file"] == str(explicit)
    assert received[0]["composition_config"].mode == "offscreen"

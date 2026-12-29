import os
import sys
from unittest.mock import Mock

import pytest

from termin.launcher import app, native_app
from termin.launcher.recent import RecentProjects


@pytest.fixture
def project(tmp_path, monkeypatch, recent_projects):
    path = tmp_path / "Port" / "Port.terminproj"
    path.parent.mkdir()
    path.write_text('{"name": "Port", "version": 1}', encoding="utf-8")
    monkeypatch.setattr(sys, "argv", ["termin_launcher", str(path.parent)])
    yield str(path)
    # Only the editor adds projects after initialization.
    assert RecentProjects().list() == recent_projects.list() == []


@pytest.mark.parametrize("mode", ["spawn", "exec"])
def test_direct_launch_passes_descriptor_and_sdk_libraries(project, monkeypatch, tmp_path, mode):
    editor = tmp_path / "bin" / ("termin_editor.exe" if os.name == "nt" else "termin_editor")
    editor.parent.mkdir()
    editor.touch()
    variable = "PATH" if os.name == "nt" else "LD_LIBRARY_PATH"
    monkeypatch.setenv("TERMIN_SDK", str(tmp_path))
    monkeypatch.setenv("TERMIN_LAUNCHER_MODE", mode)
    monkeypatch.setenv(variable, "previous")
    spawn = Mock()
    replace = Mock(side_effect=SystemExit(0))
    monkeypatch.setattr(app.subprocess, "Popen", spawn)
    monkeypatch.setattr(app.os, "execvpe", replace)

    if mode == "exec" and os.name != "nt":
        with pytest.raises(SystemExit) as exit_info:
            app.run()
        assert exit_info.value.code == 0
        spawn.assert_not_called()
        replace.assert_called_once()
        executable, args, env = replace.call_args.args
        assert executable == str(editor)
    else:
        app.run()
        replace.assert_not_called()
        spawn.assert_called_once()
        args, = spawn.call_args.args
        env = spawn.call_args.kwargs["env"]
    assert args == [str(editor), project]
    assert env[variable].split(os.pathsep) == [str(tmp_path / "lib"), "previous"]
    assert os.environ[variable] == "previous"


def test_direct_launch_reports_failure_when_editor_is_missing(project, monkeypatch, caplog):
    monkeypatch.setattr(app, "_find_editor_executable", lambda: None)
    with pytest.raises(SystemExit) as exit_info:
        app.run()
    assert exit_info.value.code == 1
    assert "Cannot find termin_editor" in caplog.text


def test_launcher_opens_native_ui_without_project_and_rejects_frontend_selector(
    recent_projects, monkeypatch, capsys,
):
    show = Mock()
    monkeypatch.setattr(native_app, "run_native_launcher", show)
    monkeypatch.setattr(sys, "argv", ["termin_launcher"])
    app.run()
    monkeypatch.setattr(sys, "argv", ["termin_launcher", "--ui=native"])
    with pytest.raises(SystemExit) as exit_info:
        app.run()
    assert exit_info.value.code == 1
    assert "--ui" in capsys.readouterr().out
    show.assert_called_once()

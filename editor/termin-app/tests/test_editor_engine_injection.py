import sys
from unittest.mock import Mock, call, sentinel

import pytest

from termin import engine
from termin.editor import run_editor


@pytest.mark.parametrize("argument", [None, "file", "directory"], ids=["windowed", "file", "directory"])
def test_init_editor_forwards_engine_and_resolved_project(monkeypatch, tmp_path, argument):
    argv = ["termin_editor"]
    project = tmp_path / "Harbor.terminproj"
    if argument:
        project.write_text('{"name": "Harbor", "version": 1}', encoding="utf-8")
        argv.extend([str(project if argument == "file" else tmp_path), "--headless"])
    monkeypatch.setattr(sys, "argv", argv)
    frontend = Mock(return_value=sentinel.session)
    monkeypatch.setattr("termin.editor_native.run_editor.init_editor_native", frontend)

    result = run_editor.init_editor(sentinel.engine, debug_resource="albedo", no_scene=True)
    assert result is sentinel.session
    frontend.assert_called_once()
    assert frontend.call_args.args == (sentinel.engine,)
    options = frontend.call_args.kwargs
    assert options["debug_resource"] == "albedo" and options["no_scene"]
    assert options["project_file"] == (str(project) if argument else None)
    assert options["composition_config"].mode == ("offscreen" if argument else "windowed")


@pytest.mark.parametrize("prepare_fails", [False, True], ids=["normal", "prepare-failed"])
def test_run_editor_shuts_down_engine_before_closing_session(monkeypatch, prepare_fails):
    host = Mock()
    host.init.return_value = host.session
    host.engine.shutdown.return_value = True
    monkeypatch.setattr(run_editor, "init_editor", host.init)

    if prepare_fails:
        host.session.prepare_engine_shutdown.side_effect = RuntimeError("prepare failed")
        with pytest.raises(RuntimeError, match="prepare failed"):
            run_editor.run_editor(host.engine)
    else:
        run_editor.run_editor(host.engine)

    assert host.mock_calls == [
        call.init(host.engine, debug_resource=None, no_scene=False),
        call.engine.run(), call.session.prepare_engine_shutdown(), call.engine.shutdown(), call.session.close(),
    ]


def test_init_editor_from_host_returns_session(monkeypatch):
    borrow = Mock(return_value=sentinel.engine)
    init = Mock(return_value=sentinel.session)
    monkeypatch.setattr(engine, "_borrow_engine_core", borrow)
    monkeypatch.setattr(run_editor, "init_editor", init)

    assert run_editor.init_editor_from_host(sentinel.capsule) is sentinel.session
    borrow.assert_called_once_with(sentinel.capsule)
    init.assert_called_once_with(sentinel.engine)

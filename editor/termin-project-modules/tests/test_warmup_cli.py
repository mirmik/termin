import io
from types import SimpleNamespace
from unittest.mock import Mock, call

import pytest

import termin.project_modules.warmup as warmup
from termin.project_modules.runtime import ProjectModulesRuntime
from termin_modules import ModuleState


@pytest.fixture
def runtime(tmp_path, monkeypatch):
    (tmp_path / "Game.terminproj").write_text("{}", encoding="utf-8")
    modules = Mock(spec_set=ProjectModulesRuntime, sync_live_scenes=True, last_error="")
    records = {name: SimpleNamespace(id=name, state=ModuleState.Loaded) for name in ("gameplay", "ui")}
    modules.find.side_effect = records.get
    modules.records.return_value = list(records.values())
    modules.load_project.return_value = modules.discover_project.return_value = True
    modules.load_module.return_value = modules.rebuild_module.return_value = True
    monkeypatch.setattr(warmup, "_project_modules_runtime", lambda: modules)
    monkeypatch.setattr(warmup, "_bootstrap_runtime", Mock())
    return modules


def test_windows_cli_reconfigures_redirected_output_to_utf8(monkeypatch):
    monkeypatch.setattr(warmup.sys, "platform", "win32")
    streams = [io.TextIOWrapper(io.BytesIO(), encoding="cp1251") for _ in range(2)]

    warmup._configure_windows_utf8_stdio(*streams)
    for stream in streams:
        stream.write("Версия MSBuild")
        stream.flush()
        assert stream.encoding == "utf-8"
        assert stream.buffer.getvalue() == "Версия MSBuild".encode()


def test_main_accepts_default_warmup_command(tmp_path, runtime):
    nested = tmp_path / "scripts" / "gameplay"
    nested.mkdir(parents=True)
    assert warmup.main(["--project", str(nested), "--quiet"]) == 0

    warmup._bootstrap_runtime.assert_called_once_with()
    runtime.load_project.assert_called_once_with(tmp_path)
    runtime.load_module.assert_not_called()
    assert runtime.set_sync_live_scenes.call_args_list == [call(False), call(True)]


def test_warmup_project_modules_loads_selected_modules(tmp_path, runtime):
    result = warmup.warmup_project_modules(tmp_path, module_ids=("gameplay",), runtime=runtime)

    assert result.success
    assert result.requested_modules == ("gameplay",)
    runtime.discover_project.assert_called_once_with(tmp_path)
    runtime.load_project.assert_not_called()
    runtime.load_module.assert_called_once_with("gameplay")
    runtime.set_sync_live_scenes.assert_not_called()


def test_warmup_project_modules_fails_on_failed_record(tmp_path, runtime):
    # The operation succeeded, but a failed record still makes the project unusable.
    runtime.find("gameplay").state = ModuleState.Failed
    result = warmup.warmup_project_modules(tmp_path, runtime=runtime)

    assert not result.success
    assert result.failed_modules == ("gameplay",)


def test_warmup_cli_runs_isolated_rebuild_without_loading_module(tmp_path, runtime):
    runtime.find("gameplay").state = ModuleState.Discovered
    assert warmup.main(["warmup", str(tmp_path), "--rebuild-module", "gameplay", "--quiet"]) == 0

    warmup._bootstrap_runtime.assert_called_once_with()
    runtime.discover_project.assert_called_once_with(tmp_path)
    runtime.rebuild_module.assert_called_once_with("gameplay")
    runtime.load_project.assert_not_called()
    runtime.load_module.assert_not_called()


def test_main_returns_error_for_unknown_selected_module(tmp_path, runtime):
    assert warmup.main(["warmup", str(tmp_path), "--module", "missing", "--quiet"]) == 1
    runtime.load_module.assert_not_called()
    assert runtime.set_sync_live_scenes.call_args_list == [call(False), call(True)]

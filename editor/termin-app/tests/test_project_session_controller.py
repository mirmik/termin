from types import SimpleNamespace
from unittest.mock import ANY, Mock, call

import pytest

from termin.base import Settings
from termin.editor_core import project_context, project_session_controller
from termin.editor_core.project_session_controller import ProjectSessionController
from termin.editor_core.settings import EditorSettings
from termin.navmesh.settings import NavigationSettingsManager
from termin.project.settings import ProjectSettingsManager
from termin.project_modules import runtime


@pytest.fixture
def project(tmp_path, monkeypatch):
    path = tmp_path / "Demo.terminproj"
    path.write_text('{"version": 1, "name": "Manifest Name"}', encoding="utf-8")
    settings = EditorSettings(Settings(str(tmp_path / "settings.json"), True), migrate_legacy=False)
    monkeypatch.setattr(EditorSettings, "_instance", settings)
    host = Mock()
    publish = host.publish
    publish.resolve_shaderc.return_value = tmp_path / "termin_shaderc"
    monkeypatch.setattr(project_session_controller, "sync_stdlib", host.sync)
    monkeypatch.setattr(project_session_controller, "log", host.log)
    monkeypatch.setattr(project_context, "set_current_project_path", publish.context)
    monkeypatch.setattr(ProjectSettingsManager, "_instance", publish.project)
    monkeypatch.setattr(NavigationSettingsManager, "_instance", publish.navigation)
    modules = SimpleNamespace(last_error="", records=tuple)
    monkeypatch.setattr(runtime, "get_project_modules_runtime", lambda: modules)

    controller = ProjectSessionController(
        set_project_state=publish.state,
        set_project_browser_root=publish.browser,
        rescan_file_resources=publish.scan,
        on_project_opened=publish.recent,
        run_module_operation=publish.modules,
        get_init_script_editor=lambda: host.finish,
        resolve_termin_shaderc=publish.resolve_shaderc,
        resolve_slangc=lambda: None,
        get_render_engine=lambda: host.engine,
        show_error=host.error,
        show_warning=host.warning,
    )
    return path, controller, host


@pytest.mark.parametrize("contents", [
    "not json",
    "[]",
    '{"version": 2, "name": "Wrong Version"}',
    '{"version": true, "name": "Boolean Version"}',
    '{"version": 1, "name": ""}',
])
def test_invalid_descriptor_stops_before_sync_or_publication(project, contents):
    path, controller, host = project
    path.write_text(contents, encoding="utf-8")

    assert not controller.initialize_project(str(path), host.completed)
    host.sync.assert_not_called()
    host.error.assert_called_once_with("Project Validation Failed", ANY)
    host.log.error.assert_called_once()
    host.completed.assert_called_once_with(False)
    assert not host.publish.mock_calls
    assert controller.project_file is EditorSettings.instance().get_last_project_file() is None


def test_sync_failure_leaves_the_session_free_for_retry(project):
    path, controller, host = project
    host.sync.side_effect = OSError("copy failed")
    assert not controller.initialize_project(str(path), host.completed)
    host.sync.assert_called_once_with(path.parent)
    host.error.assert_called_once_with("Standard Library Sync Failed", ANY)
    host.completed.assert_called_once_with(False)
    assert not host.publish.mock_calls
    assert controller.project_file is EditorSettings.instance().get_last_project_file() is None

    host.sync.side_effect = None
    assert controller.initialize_project(str(path))
    host.publish.modules.call_args.args[-1](True)
    assert controller.project_file == path


@pytest.mark.parametrize("success", [True, False], ids=["loaded", "degraded"])
def test_project_is_published_before_modules_and_only_success_runs_init(project, success):
    path, controller, host = project
    root = path.parent
    (root / "InitScript.py").write_text("editor.init(project_root)\n", encoding="utf-8")
    assert controller.initialize_project(str(path), host.finish.completed)
    host.sync.assert_called_once_with(root)
    assert controller.project_file == EditorSettings.instance().get_last_project_file() == path
    assert host.publish.mock_calls == [
        call.context(root), call.resolve_shaderc(), call.project.set_project_path(root),
        call.navigation.set_project_path(root),
        call.state(str(root), "Manifest Name"), call.browser(str(root)), call.scan(),
        call.recent(path), call.modules(runtime.get_project_modules_runtime(), root, ANY),
    ]
    assert not host.finish.mock_calls
    finish = host.publish.modules.call_args.args[-1]
    finish(success)
    if success:
        assert host.finish.mock_calls == [call.init(root), call.completed(True)]
        host.error.assert_not_called()
    else:
        assert host.finish.mock_calls == [call.completed(False)]
        host.error.assert_called_once_with("Project Module Load Failed", ANY)

    # Even a degraded session owns the project until this process exits.
    other = root / "Other.terminproj"
    other.write_bytes(path.read_bytes())
    host.reset_mock()
    assert not controller.initialize_project(str(other), host.completed)
    host.error.assert_called_once_with("Project Already Initialized", ANY)
    host.completed.assert_called_once_with(False)
    host.sync.assert_not_called()
    assert not host.publish.mock_calls
    assert controller.project_file == EditorSettings.instance().get_last_project_file() == path


def test_restore_uses_saved_project_and_warns_once_if_slangc_is_missing(project):
    path, controller, host = project
    assert not controller.restore_project()
    assert not host.publish.mock_calls
    EditorSettings.instance().set_last_project_file(path)
    assert controller.restore_project(on_complete=host.completed)
    host.publish.modules.call_args.args[-1](True)
    assert controller.project_file == path
    host.completed.assert_called_once_with(True)
    host.warning.assert_called_once_with("Slang Compiler Unavailable", ANY)
    message = host.warning.call_args.args[1]
    assert "Edit > Settings... > Slang Compiler" in message and "Shader/slangCompiler" in message
    host.log.warning.assert_called_once()
    host.engine.configure_shader_artifacts.assert_not_called()

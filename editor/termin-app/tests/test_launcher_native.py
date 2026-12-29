from unittest.mock import Mock, call

import pytest

from termin.gui_native import EventResult, KeyCode, KeyEvent, KeyEventType
from termin.launcher.controller import LaunchResult, LauncherController, LauncherServices
from termin.launcher.native_app import NativeLauncherProjection
from termin.launcher.recent import RecentProjects
from termin.project import create_project


@pytest.fixture
def launcher(tmp_path, monkeypatch, recent_projects, text_document, click_widget):
    monkeypatch.setenv("HOME", str(tmp_path))
    monkeypatch.setenv("USERPROFILE", str(tmp_path))
    for name in ("Second", "First"):
        recent_projects.add(create_project(name, tmp_path))
    launch = Mock(return_value=LaunchResult(started=True, should_quit=True))
    services = LauncherServices(create_project=create_project, launch_editor=launch, report_error=Mock())
    window = NativeLauncherProjection(text_document, LauncherController(recent_projects, services))

    def click(name):
        text_document.layout_roots(window.viewport())
        click_widget(window.widgets[name].widget)

    yield window, click, launch
    window.close()
    assert window.active_file_dialog_count == text_document.overlay_count == text_document.live_widget_count == 0


def test_recent_selection_survives_back_and_failed_activation_can_be_retried(launcher, tmp_path):
    window, click, launch = launcher
    state = window.controller.state
    assert window.root.stable_id == "launcher.main"
    assert not window.widgets["open"].widget.enabled
    assert not window.widgets["remove"].widget.enabled
    assert not window.controller.open_selected_project()
    assert window.widgets["recent_list"].select(1)
    path = str(tmp_path / "Second" / "Second.terminproj")
    assert state.selected_project_path == path
    click("new")
    click("back")
    projects = window.widgets["recent_list"]
    assert projects.selected_indices == [1]
    assert window.widgets["open"].widget.enabled and window.widgets["remove"].widget.enabled

    launch.return_value = LaunchResult(started=False, error="editor unavailable")
    enter = KeyEvent()
    enter.type, enter.key = KeyEventType.Down, KeyCode.Enter
    assert projects.widget.dispatch_key_event(enter) == EventResult.Handled
    assert window.widgets["error"].text == "editor unavailable"
    assert not state.should_quit
    launch.return_value = LaunchResult(started=True, should_quit=True)
    click("open")
    assert launch.call_args_list == [call(path), call(path)]
    assert state.should_quit and not window.widgets["error"].visible
    assert [entry["name"] for entry in RecentProjects().list()] == ["First", "Second"]


def test_remove_clears_selection_and_open_existing_dispatches_only_on_accept(launcher, tmp_path):
    window, click, launch = launcher
    window.widgets["recent_list"].select(0)
    click("remove")
    assert window.controller.state.selected_project_path is None
    assert not window.widgets["open"].widget.enabled
    assert [item.name for item in window.controller.state.recent_projects] == ["Second"]
    assert [entry["name"] for entry in RecentProjects().list()] == ["Second"]

    project = tmp_path / "Game.terminproj"
    project.write_text('{"name": "Game", "version": 1}', encoding="utf-8")
    click("open_existing")
    dialog, = window._file_dialogs.values()
    assert dialog.activate("cancel")
    assert window.active_file_dialog_count == 0
    launch.assert_not_called()
    click("open_existing")
    dialog, = window._file_dialogs.values()
    index = next(i for i, entry in enumerate(dialog.model.entries) if entry.path == str(project))
    assert dialog.model.select(index) and dialog.activate("accept")
    assert window.active_file_dialog_count == 0
    launch.assert_called_once_with(str(project))


def test_new_project_reports_invalid_input_and_dispatches_created_descriptor(launcher, tmp_path):
    window, click, launch = launcher
    click("new")
    assert window.root.stable_id == "launcher.new-project"
    fields = window.widgets
    click("create")
    assert fields["error"].visible and "required" in fields["error"].text
    fields["name"].text = "First"
    fields["location"].text = str(tmp_path)
    click("create")
    assert "already exists" in fields["error"].text
    launch.assert_not_called()

    fields["name"].text = "  Demo  "
    click("browse")
    dialog, = window._file_dialogs.values()
    assert dialog.model.current_directory == str(tmp_path)
    destination = tmp_path / "Projects"
    destination.mkdir()
    assert dialog.model.navigate(str(destination)) and dialog.activate("accept")
    assert fields["location"].text == str(destination)
    fields["location"].text = f"  {destination}  "
    click("create")
    project = destination / "Demo" / "Demo.terminproj"
    assert project.is_file() and not fields["error"].visible
    launch.assert_called_once_with(str(project))


def test_close_with_directory_picker_open(launcher):
    window, click, _ = launcher
    click("new")
    click("browse")
    assert window.active_file_dialog_count == 1
    assert window.document.overlay_count == 1

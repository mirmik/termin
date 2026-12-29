from types import SimpleNamespace
from unittest.mock import Mock

import pytest

from termin.base import Key
from termin.editor_core.modules_panel_model import ModulesPanelController
from termin.editor_native.modules_panel import build_native_modules_panel
from termin.editor_native.shell import build_native_editor_shell
from termin.gui_native import Rect
from termin.project_modules import ProjectModulesRuntime
from termin_modules import ModuleCleanupPhase, ModuleEventKind, ModuleKind, ModuleState


@pytest.fixture
def runtime():
    runtime = Mock(spec=ProjectModulesRuntime)
    runtime.records.return_value = [SimpleNamespace(id="game", kind=ModuleKind.Python, state=ModuleState.Loaded)]
    runtime.dirty_modules.return_value = {}
    runtime.needs_rebuild.return_value = False
    runtime.needs_reload.return_value = False
    return runtime


@pytest.fixture
def controller(runtime):
    controller = ModulesPanelController(runtime)
    yield controller
    controller.close()
    runtime.remove_listener.assert_called_once_with(*runtime.add_listener.call_args.args)


@pytest.fixture
def docked_modules(text_document, controller):
    shell = build_native_editor_shell(text_document)
    panel = build_native_modules_panel(text_document, controller)
    shell.debug_tabs.add_page("Modules", panel.root)

    def toggle(_index, command_id, command):
        if command_id == shell.modules_command:
            shell.set_profiler_docked(command.checked)

    shell.menu_route("debug").connect_activated(toggle)
    assert shell.menu_bar.dispatch_shortcut(Key.F8.value, 0)
    text_document.layout_roots(Rect(0, 0, 1600, 900))
    assert shell.profiler_host.visible and shell.profiler_host.bounds.width > 0
    yield panel
    assert shell.menu_bar.dispatch_shortcut(Key.F8.value, 0)
    assert not shell.profiler_host.visible


def test_refresh_and_reload_keep_selection_by_id(docked_modules, controller, runtime, click_widget):
    panel = docked_modules
    assert panel.table_model.row_at(0).data.cells == ["game", "loaded", "python"]
    assert panel.status.text == "1 loaded"
    build = panel.commands["build"]
    assert not panel.command_model.command(build).data.enabled
    assert not controller.build_selected()
    runtime.prepare_module_artifacts.assert_not_called()

    assert panel.table.select(0)
    runtime.needs_rebuild.assert_called_once_with("game")
    runtime.needs_reload.assert_called_once_with("game")
    runtime.records.return_value.append(SimpleNamespace(id="core", kind=ModuleKind.Cpp, state=ModuleState.Loaded))
    panel.refresh()
    assert panel.status.text == "2 loaded" and panel.table.selected_indices == [1]
    runtime.dirty_modules.return_value = {"game": ("source",)}
    runtime.needs_reload.side_effect = lambda module_id: module_id == "core"
    panel.refresh()
    assert panel.status.text == "2 loaded, 2 changed"
    assert panel.table_model.row_at(0).data.cells == ["core", "loaded", "cpp (reload pending)"]
    assert panel.table_model.row_at(1).data.cells == ["game", "loaded", "python (dirty)"]
    assert panel.table.selected_indices == [1] and panel.command_model.command(build).data.enabled

    runtime.needs_reload.side_effect = None
    notify, = runtime.add_listener.call_args.args
    notify(SimpleNamespace(kind=ModuleEventKind.Loaded, module_id="core", message=""))
    assert panel.status.text == "2 loaded, 1 changed" and panel.table.selected_indices == [1]

    def prepare():
        assert not panel.command_model.command(build).data.enabled
        runtime.reload_module.assert_not_called()
        output, = runtime.add_build_output_listener.call_args.args
        output("game", "built")
        runtime.dirty_modules.return_value = {}
        return True

    runtime.prepare_module_artifacts.side_effect = prepare
    runtime.reload_module.return_value = True
    index = panel.command_model.index_of(panel.commands["reload"])
    click_widget(panel.toolbar.widget, panel.toolbar.item_rects[index])
    runtime.reload_module.assert_called_once_with("game")
    runtime.remove_build_output_listener.assert_called_once_with(*runtime.add_build_output_listener.call_args.args)
    assert panel.log_view.text.splitlines()[-2:] == ["[game] built", "Complete."]
    assert panel.table.selected_indices == [1] and panel.command_model.command(build).data.enabled

    runtime.records.return_value = []
    panel.refresh()
    assert not panel.table.selected_indices and controller.snapshot().selected_module is None
    assert not panel.command_model.command(build).data.enabled


def test_discovery_does_not_republish_failures_raised_during_refresh(controller, runtime):
    publish = Mock()
    controller.set_changed_handler(publish)
    notify, = runtime.add_listener.call_args.args

    def needs_rebuild(module_id):
        notify(SimpleNamespace(kind=ModuleEventKind.Failed, module_id=module_id, message="descriptor rejected"))
        return False

    runtime.needs_rebuild.side_effect = needs_rebuild
    notify(SimpleNamespace(kind=ModuleEventKind.Discovered, module_id="game", message=""))
    runtime.needs_rebuild.assert_called_once_with("game")
    publish.assert_called_once()
    assert publish.call_args.args[0].selected_module is None


def test_failed_modules_distinguish_cleanup_from_reload_recovery(controller, runtime):
    runtime.records.return_value = [
        SimpleNamespace(id="game", kind=ModuleKind.Python, state=ModuleState.Failed),
        SimpleNamespace(id="core", kind=ModuleKind.Cpp, state=ModuleState.CleanupFailed,
                        cleanup_phase=ModuleCleanupPhase.RevokeContributions),
    ]
    runtime.dirty_modules.return_value = {"core": ("source",)}
    runtime.needs_rebuild.side_effect = lambda module_id: module_id == "core"
    snapshot = controller.snapshot()
    assert snapshot.status == "2 failed, 1 changed"
    core, game = snapshot.rows
    assert core.status == "cleanup-failed"
    assert core.details == "cpp (run Unload to finish revoke-contributions, then load again, dirty, stale)"
    assert game.status == "failed"
    assert game.details == "python (fix the module error, then load again)"

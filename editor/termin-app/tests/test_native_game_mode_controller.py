from unittest.mock import Mock

from termin.gui_native import tc_ui_document_create, tc_ui_document_destroy
from termin.editor_core.signal import Signal
from termin.editor_native.game_mode_controller import NativeGameModeController
from termin.editor_native.shell import build_native_editor_shell
from termin.base import Key


class _GameModeModel:
    def __init__(self) -> None:
        self.is_game_mode = False
        self.state_changed = Signal()
        self.mode_entered = Signal()

    def toggle_game_mode(self) -> None:
        self.is_game_mode = not self.is_game_mode
        self.state_changed.emit(self)
        self.mode_entered.emit(self.is_game_mode, object(), ["expanded"])


def test_native_game_mode_controller_gates_play_and_projects_f5_transitions(request):
    document = tc_ui_document_create()
    request.addfinalizer(lambda: tc_ui_document_destroy(document))
    shell = build_native_editor_shell(document)
    model = _GameModeModel()
    hierarchy, render = Mock(), Mock()
    controller = NativeGameModeController(
        model,
        menu_bar=shell.menu_bar,
        game_menu_model=shell.game_menu_model,
        game_play_command=shell.game_play_command,
        tool_bar=shell.tool_bar,
        toolbar_model=shell.toolbar_model,
        toolbar_play_command=shell.toolbar_play_command,
        scene_hierarchy=hierarchy,
        status_bar=shell.status_bar,
        request_render=render,
    )
    request.addfinalizer(controller.close)

    def check_commands(label, enabled=True):
        menu = shell.game_menu_model.command(shell.game_play_command).data
        tool = shell.toolbar_model.command(shell.toolbar_play_command).data
        assert menu.enabled == tool.enabled == enabled
        assert menu.label == tool.label == label

    check_commands("Play")
    controller.set_available(False)
    check_commands("Play", enabled=False)
    assert not shell.menu_bar.dispatch_shortcut(Key.F5.value, 0)
    assert not model.is_game_mode

    controller.set_available(True)
    check_commands("Play")
    for playing, label, status in [(True, "Stop", "Game mode"), (False, "Play", "Editor mode")]:
        render.reset_mock()
        hierarchy.reset_mock()
        assert shell.menu_bar.dispatch_shortcut(Key.F5.value, 0)
        assert model.is_game_mode is playing
        check_commands(label)
        assert shell.status_bar.text == status
        hierarchy.set_expanded_entity_uuids.assert_called_once_with(["expanded"])
        render.assert_called()

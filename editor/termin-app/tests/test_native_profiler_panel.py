from unittest.mock import Mock

from termin.base import Key
from termin.base.profiler import FrameProfile, Profiler, SectionTiming
from termin.editor_core.profiler_model import ProfilerController
from termin.editor_native.profiler_panel import build_native_profiler_panel, connect_profiler_menu_toggle
from termin.editor_native.shell import build_native_editor_shell
from termin.gui_native import Rect


def _click_command(panel, command, click_widget):
    index = panel.command_model.index_of(command)
    click_widget(panel.toolbar.widget, panel.toolbar.item_rects[index])


def test_profiler_shortcut_docks_and_hides_without_stopping_capture(document, click_widget, request_ui_render):
    shell = build_native_editor_shell(document)
    source = Mock(spec=Profiler, enabled=False)
    set_include_ui = Mock()
    controller = ProfilerController(source, get_include_ui=lambda: True, set_include_ui=set_include_ui)
    panel = build_native_profiler_panel(document, controller)
    shell.debug_tabs.add_page("Profiler", panel.root)
    panel.root.visible = False
    connect_profiler_menu_toggle(
        shell.menu_bar, shell.profiler_command, panel, request_ui_render, shell.set_profiler_docked,
    )
    assert shell.menu_bar.dispatch_shortcut(Key.F7.value, 0)
    assert panel.root.visible and shell.profiler_host.visible and source.enabled
    request_ui_render.assert_called_once_with()
    document.layout_roots(Rect(0, 0, 1280, 720))
    assert shell.profiler_host.bounds.x > shell.inspector_host.bounds.x
    assert shell.profiler_host.bounds.height == shell.workspace_host.bounds.height
    _click_command(panel, panel.include_ui_command, click_widget)
    set_include_ui.assert_called_once_with(False)
    assert shell.menu_bar.dispatch_shortcut(Key.F7.value, 0)
    assert not panel.root.visible and not shell.profiler_host.visible
    assert source.enabled


def test_profiler_samples_every_frame_but_refreshes_the_tree_at_10_hz(document, click_widget):
    source = Mock(spec=Profiler, enabled=False)
    panel = build_native_profiler_panel(document, ProfilerController(source))
    assert document.add_root(panel.root.handle)
    document.layout_roots(Rect(0, 0, 480, 640))
    _click_command(panel, panel.enable_command, click_widget)
    table = panel.table_model

    def publish(number, now):
        render = SectionTiming(
            "Render", cpu_ms=21 - number, children_ms=8, children={"Compose": SectionTiming("Compose", cpu_ms=8)},
        )
        source.last_complete_frame.return_value = FrameProfile(
            number, interval_ms=99 + number, active_ms=20, sections={"Render": render},
        )
        assert panel.update(now=now)

    publish(1, 0.0)
    assert "10 FPS" in panel.status_bar.text and "CPU active 20.00 ms" in panel.status_bar.text
    render = table.find('["Render"]')
    compose, = table.node(render).children
    assert table.node(compose).data.cells[0] == "Compose"
    assert panel.table_widget.expanded(render)
    panel.table_widget.set_expanded(render, False)

    publish(2, 0.03)
    publish(3, 0.08)
    assert "frame 1" in panel.status_bar.text
    assert table.node(render).data.cells[1] == "20.00"
    publish(4, 0.11)
    assert not panel.update(now=0.12)
    assert panel.frame_time_model.samples == [100, 101, 102, 103]
    assert "frame 4" in panel.status_bar.text
    assert table.find('["Render"]') == render
    assert table.node(render).data.cells[1] != "20.00"
    assert not panel.table_widget.expanded(render)

    _click_command(panel, panel.clear_command, click_widget)
    source.clear_history.assert_called_once_with()
    assert panel.frame_time_model.samples == [] and table.node_count == 0
    assert "waiting" in panel.status_bar.text
    source.last_complete_frame.return_value = FrameProfile(5, interval_ms=15)
    assert panel.update(now=0.13)
    assert panel.frame_time_model.samples == [15]
    assert "frame 5" in panel.status_bar.text

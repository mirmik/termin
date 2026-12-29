import pytest

from termin.base.profiler import Profiler
from termin.editor._editor_native import FrameProfilerController
from termin.editor_native.frame_profiler import build_native_frame_profiler, connect_frame_profiler_command
from termin.gui_native import PresentationMetrics, Rect, Size


@pytest.fixture
def captured_profiler(engine, editor_windows, text_renderer, debug_menu):
    shell, activate = debug_menu
    source = Profiler.instance()
    profiler = build_native_frame_profiler(editor_windows, FrameProfilerController(engine, capacity=4))
    try:
        profiler.document.presentation_metrics = PresentationMetrics.identity(Size(1180, 760))
        text_renderer.bind_text_measurer(profiler.document)
        # Start from an acknowledged empty history, so opening the window doesn't
        # consume the first refresh interval before any samples arrive.
        profiler.clear()
        activate(shell.frame_profiler_command, connect_frame_profiler_command, profiler)
        assert profiler.controller.capturing and not profiler.needs_polling
        profiler.controller.set_profiling(True)
        for name in ("First", "Second"):
            source.begin_frame()
            with source.section(name):
                pass
            source.end_frame()
        repaint = profiler.window.content.adapter.request_repaint
        repaint.reset_mock()
        assert profiler.update()
        repaint.assert_called()
        profiler.document.layout_roots(Rect(0, 0, 1180, 760))
        yield profiler
    finally:
        profiler.close()
        source.clear_history()
    assert not profiler.document.valid


def test_frame_selection_pauses_follow_until_the_toolbar_resumes_it(captured_profiler, click_widget):
    profiler = captured_profiler
    controller = profiler.controller
    timeline = profiler.timeline
    sections = profiler.section_table.model
    first, second = timeline.model.samples
    assert timeline.selected_id == controller.selected_frame_number == second.stable_id
    assert sections.node(sections.roots[0]).data.cells[0] == "Second"

    assert timeline.select(first.stable_id)
    assert not timeline.follow_latest and not controller.follow_latest
    assert sections.node(sections.roots[0]).data.cells[0] == "First"
    toolbar = profiler.toolbar
    follow = next(i for i, cmd in enumerate(toolbar.model.commands) if cmd.data.stable_id == "follow")
    click_widget(toolbar.widget, toolbar.item_rects[follow])
    assert timeline.follow_latest and controller.follow_latest
    assert timeline.selected_id == controller.selected_frame_number == second.stable_id

    profiler.clear()
    assert timeline.model.samples == [] and timeline.selected_id is None
    assert sections.node_count == 0
    profiler.dismiss()
    assert not controller.capturing and not profiler.update()


def test_switching_sources_resumes_follow_and_polls_only_a_visible_remote(captured_profiler, click_widget):
    profiler = captured_profiler
    controller, timeline = profiler.controller, profiler.timeline
    first, second = timeline.model.samples
    assert timeline.select(first.stable_id)
    for port, token in (("9", ""), ("-1", "key"), ("65536", "key"), ("abc", "key")):
        profiler.remote_port.text = port
        profiler.remote_token.text = token
        click_widget(profiler.connect_remote_button.widget)
        assert "1 to 65535" in controller.status_model.text
        assert not profiler.needs_polling and timeline.selected_id == first.stable_id

    # Source selection is synchronous even without a listening target.
    profiler.remote_port.text = "9"
    repaint = profiler.window.content.adapter.request_repaint
    repaint.reset_mock()
    click_widget(profiler.connect_remote_button.widget)
    assert profiler.needs_polling
    assert timeline.follow_latest and controller.follow_latest
    repaint.assert_called_once_with()
    click_widget(profiler.use_local_button.widget)
    assert not profiler.needs_polling and not controller.capturing
    assert timeline.follow_latest and controller.follow_latest
    assert timeline.selected_id == controller.selected_frame_number == second.stable_id

    click_widget(profiler.connect_remote_button.widget)
    assert profiler.needs_polling
    profiler.dismiss()
    assert not profiler.needs_polling

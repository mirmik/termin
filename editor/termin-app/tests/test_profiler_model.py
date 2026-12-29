from unittest.mock import Mock

import pytest

from termin.base.profiler import FrameProfile, Profiler, SectionTiming
from termin.editor_core.profiler_capture import ProfilerCaptureCoordinator
from termin.editor_core.profiler_model import ProfilerController, ProfilerPresentationModel


def test_summary_sorts_siblings_and_keeps_slashes_in_section_names():
    frame = FrameProfile(
        1, interval_ms=100, active_ms=20,
        sections={
            "Events": SectionTiming("Events", cpu_ms=8),
            "Render/UI": SectionTiming(
                "Render/UI", cpu_ms=12, children_ms=3,
                children={"Compose": SectionTiming("Compose", cpu_ms=3, call_count=2)},
            ),
        },
    )
    snapshot = ProfilerPresentationModel().update(frame)
    assert snapshot.fps == 10
    render, compose, events = snapshot.rows
    assert render.path == ("Render/UI",) and render.has_children
    assert compose.path == ("Render/UI", "Compose")
    assert events.path == ("Events",)
    assert (compose.depth, compose.call_count) == (1, 2)
    assert (render.percent, render.coverage_percent) == (60, 25)


def test_summary_smooths_by_elapsed_frame_count_and_decays_absent_sections():
    controller = ProfilerController(presentation=ProfilerPresentationModel(ema_alpha=0.5))
    controller.present_frame(FrameProfile(
        1, interval_ms=100, active_ms=20, sections={"Work": SectionTiming("Work", cpu_ms=10)},
    ))
    # Three elapsed frames leave one eighth of each old measurement.
    sample = controller.present_frame(FrameProfile(
        4, interval_ms=20, active_ms=12, sections={"Work": SectionTiming("Work", cpu_ms=2)},
    ))
    assert (sample.interval_ms, sample.active_ms, sample.rows[0].cpu_ms) == (30, 13, 3)
    assert sample.fps == pytest.approx(1000 / 30)
    empty = controller.present_frame(FrameProfile(5, interval_ms=10, active_ms=5))
    assert (empty.interval_ms, empty.active_ms, empty.rows[0].cpu_ms) == (20, 9, 1.5)


def test_summary_clear_skips_old_frames_without_erasing_shared_history():
    source = Mock(spec=Profiler, enabled=False)
    capture = ProfilerCaptureCoordinator(source)
    summary = ProfilerController(source, capture_coordinator=capture)
    summary.set_enabled(True)
    assert source.enabled
    capture.acquire("other")
    source.last_complete_frame.return_value = FrameProfile(1)
    assert summary.poll().frame_number == 1
    assert summary.poll() is None

    source.last_complete_frame.return_value = FrameProfile(2)
    summary.clear()
    source.clear_history.assert_not_called()
    assert summary.poll() is None
    source.last_complete_frame.return_value = FrameProfile(3)
    assert summary.poll().frame_number == 3

    summary.set_enabled(False)
    assert not summary.enabled and source.enabled
    assert capture.consumers == ("other",)
    capture.release("other")
    assert not source.enabled


def test_profiler_controller_requires_explicit_include_ui_boundary():
    with pytest.raises(RuntimeError, match="include-UI host boundary"):
        ProfilerController().set_include_ui(True)

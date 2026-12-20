"""Failure paths for one-shot capture, including teardown with a pending request."""

from types import SimpleNamespace
from unittest.mock import Mock

import pytest

from termin.engine import FrameGraphDebuggerState
from termin.player import stages


@pytest.fixture
def graph(monkeypatch):
    device = Mock()
    manager = SimpleNamespace(render_engine=SimpleNamespace(tgfx2_device=device))
    target = SimpleNamespace(id=1, pipeline_handle=(1, 5), label="Screen", renderable=True, pipeline=Mock())
    writer = SimpleNamespace(index=0, name="Light", writes=["lit"], enabled=True, passthrough=False)
    target.pipeline.get_pass_at.return_value.serialize_data.return_value = {"output": "lit", "input": "base"}
    observers = []

    def observe(current):
        assert current is manager
        model = Mock(targets=[target], resolved_pipeline_handle=target.pipeline_handle)
        model.passes.return_value = [writer]
        model.resources.return_value = ["base", "lit"]
        model.state = FrameGraphDebuggerState.Captured
        model.capture = Mock(error=None, width=8, height=4, is_depth=False)
        model.capture.has_capture.return_value = True
        observers.append(model)
        return model

    monkeypatch.setattr(stages, "FrameGraphDebugger", observe)
    yield manager, device, target, writer, observers
    for model in observers:
        model.close.assert_called_once_with()


@pytest.mark.parametrize("source, selector, message", [
    ("base", "Missing", "Screen"),
    ("missing", None, "Unknown resource"),
    (("Unknown", "output"), None, "Unknown pass"),
    (("Light", "input"), None, "Unknown output"),
])
def test_bad_request_does_not_render(graph, source, selector, message):
    manager, _, _, _, _ = graph
    draw = Mock()
    with pytest.raises(ValueError, match=message):
        stages._capture_stages(manager, draw, None, {"result": source}, selector)
    draw.assert_not_called()


def test_selection_rejects_duplicate_label_and_replaced_pipeline(graph):
    manager, _, target, _, observers = graph
    saved, = stages._capture_targets(manager)
    model = observers[0]
    model.targets = [target, target]
    with pytest.raises(ValueError, match="Ambiguous"):
        stages._choose_target(model, "Screen")
    target.pipeline_handle = (1, 6)
    with pytest.raises(ValueError, match="stale"):
        stages._capture_stages(manager, Mock(), None, {"hdr": "lit"}, saved)


@pytest.mark.parametrize("failure, message", [
    ("draw", "draw failed"),
    ("skip", "disabled"),
    ("stale", "did not produce"),
    ("missing", "resource unavailable"),
    ("read", "Readback failed.*lighting"),
    ("exception", "read failed"),
])
def test_capture_releases_all_requests_on_failure(graph, failure, message):
    manager, device, _, writer, observers = graph

    def draw():
        first, second = observers
        first.request_resource.assert_called_once_with("base")
        second.request_resource.assert_called_once_with("lit")
        if failure == "draw":
            raise RuntimeError("draw failed")
        if failure == "skip":
            writer.enabled = False
        if failure == "stale":
            second.state = FrameGraphDebuggerState.WaitingFrame
        if failure == "missing":
            second.state = FrameGraphDebuggerState.Error

    device.read_texture_rgba_float.side_effect = [True, OSError("read failed") if failure == "exception" else False]
    with pytest.raises(RuntimeError, match=message):
        stages._capture_stages(manager, draw, None, {"base": "base", "lighting": ("Light", "output")}, None)
    if failure in ("read", "exception"):
        assert device.read_texture_rgba_float.call_count == 2

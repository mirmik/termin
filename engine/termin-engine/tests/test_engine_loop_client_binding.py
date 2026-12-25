import gc
import weakref

import pytest

from termin.base.profiler import Profiler
from termin.engine import EngineCore, EngineLoopClient, EngineLoopPlan


@pytest.fixture
def profiler():
    capture = Profiler.instance()
    was_enabled = capture.enabled
    capture.enabled = True
    capture.clear_history()
    try:
        yield capture
    finally:
        capture.clear_history()
        capture.enabled = was_enabled


@pytest.mark.parametrize("include_ui", [False, True])
def test_planned_python_loop_services_idle_without_frames(profiler, include_ui) -> None:
    engine = EngineCore()
    engine.profile_ui = include_ui
    events = []

    def wait(deadline):
        events.append(("wait", deadline))
        engine.stop()

    client = EngineLoopClient(
        poll_events=lambda: events.append(("poll", None)),
        should_continue=lambda: True,
        on_shutdown=lambda: events.append(("shutdown", None)),
        plan_work=lambda now: EngineLoopPlan(),
        wait_until=wait,
        wake=lambda: events.append(("wake", None)),
        before_frame=lambda dt: events.append(("frame", dt)),
        after_frame=lambda: events.append(("present", None)),
        monotonic_time=lambda: 10.0,
    )
    connection = engine.attach_loop_client(client)
    engine.run()
    assert events == [("poll", None), ("wait", None), ("wake", None), ("shutdown", None)]
    assert not engine.last_frame_rendered
    connection.detach()
    assert not profiler.history


@pytest.mark.parametrize("include_ui", [False, True])
def test_frame_driven_ui_profiling_wraps_poll_only(profiler, include_ui) -> None:
    engine = EngineCore()
    engine.target_fps = 0.0
    engine.profile_ui = include_ui

    def poll():
        with profiler.section("Events"):
            engine.scene_manager.request_render()

    connection = engine.attach_loop_client(EngineLoopClient(
        poll_events=poll, should_continue=lambda: True, on_shutdown=lambda: None,
        after_frame=engine.stop,
    ))
    engine.run()
    connection.detach()
    frame, = profiler.history
    assert {"SceneManager Tick", "SceneManager Render"} <= frame.sections.keys()
    assert "Events" not in frame.sections
    assert ("UI" in frame.sections) == include_ui
    if include_ui:
        assert frame.sections["UI"].call_count == 1
        assert set(frame.sections["UI"].children) == {"Events"}


@pytest.mark.parametrize("planned, stop_at", [
    (False, "poll"), (False, "continue"), (True, "poll"), (True, "continue"), (True, "plan"),
])
def test_stop_before_frame_skips_update_and_presentation(planned, stop_at) -> None:
    engine = EngineCore()
    events = []

    def callback(stage):
        events.append(stage)
        if stage == stop_at:
            engine.stop()
        return True

    def plan(now):
        callback("plan")
        return EngineLoopPlan(frame_requested=True)

    client = EngineLoopClient(
        poll_events=lambda: callback("poll"),
        should_continue=lambda: callback("continue"),
        before_frame=lambda dt: callback("before"),
        after_frame=lambda: callback("after"),
        on_shutdown=lambda: callback("shutdown"),
    )
    if planned:
        client.plan_work = plan
        client.wait_until = lambda deadline: engine.stop()
        client.wake = lambda: None
    connection = engine.attach_loop_client(client)
    engine.run()
    connection.detach()
    stages = ["poll", "continue", "plan"]
    assert events == stages[:stages.index(stop_at) + 1] + ["shutdown"]


def test_failed_shutdown_releases_loop_for_another_run() -> None:
    engine = EngineCore()
    shutdowns = []

    def shutdown():
        shutdowns.append(engine.is_running())
        if len(shutdowns) == 1:
            raise RuntimeError("failed shutdown")

    connection = engine.attach_loop_client(EngineLoopClient(engine.stop, lambda: True, shutdown))
    with pytest.raises(RuntimeError, match="failed shutdown"):
        engine.run()
    engine.run()
    assert shutdowns == [False, False]
    connection.detach()


@pytest.mark.parametrize("include_ui", [False, True])
def test_planned_ui_profiling_excludes_poll_and_keeps_scene_at_root(profiler, include_ui) -> None:
    engine = EngineCore()
    engine.target_fps = 0.0
    engine.profile_ui = include_ui
    calls = []

    def poll():
        with profiler.section("Events"):
            calls.append("poll")

    def before(dt):
        with profiler.section("Editor Camera"):
            calls.append("before")
            engine.scene_manager.request_render()
            # A change made inside a frame takes effect on the next frame.
            engine.profile_ui = not include_ui

    def after():
        with profiler.section("UI Compose"):
            calls.append("after")
            if len(calls) == 6:
                engine.stop()

    connection = engine.attach_loop_client(EngineLoopClient(
        poll_events=poll, should_continue=lambda: len(calls) <= 6, on_shutdown=lambda: None,
        plan_work=lambda now: EngineLoopPlan(frame_requested=True),
        wait_until=lambda deadline: engine.stop(), wake=lambda: None,
        before_frame=before, after_frame=after,
    ))
    engine.run()
    connection.detach()
    assert calls == ["poll", "before", "after"] * 2
    assert len(profiler.history) == 2
    for frame, visible in zip(profiler.history, (include_ui, not include_ui), strict=True):
        assert {"SceneManager Tick", "SceneManager Render"} <= frame.sections.keys()
        assert {"Events", "Editor Camera", "UI Compose"}.isdisjoint(frame.sections)
        assert ("UI" in frame.sections) == visible
        if visible:
            assert frame.sections["UI"].call_count == 2
            assert set(frame.sections["UI"].children) == {"Editor Camera", "UI Compose"}


def test_python_engine_requires_an_attached_loop_client() -> None:
    engine = EngineCore()

    with pytest.raises(RuntimeError, match="requires an attached loop client"):
        engine.run()

    assert not engine.is_running()


def test_python_loop_client_attaches_runs_and_detaches_atomically() -> None:
    engine = EngineCore()
    engine.target_fps = 0.0
    calls = {"poll": 0, "continue": 0, "shutdown": 0}

    client = EngineLoopClient(
        poll_events=lambda: calls.__setitem__("poll", calls["poll"] + 1),
        should_continue=lambda: (
            calls.__setitem__("continue", calls["continue"] + 1) or False
        ),
        on_shutdown=lambda: calls.__setitem__(
            "shutdown", calls["shutdown"] + 1
        ),
    )
    connection = engine.attach_loop_client(client)

    assert connection.connected()
    assert bool(connection)
    engine.run()
    assert calls == {"poll": 1, "continue": 1, "shutdown": 1}

    connection.detach()
    assert not connection.connected()
    assert not connection


def test_python_loop_client_rejections_preserve_existing_connection() -> None:
    engine = EngineCore()
    calls = {"poll": 0}
    first = EngineLoopClient(
        poll_events=lambda: calls.__setitem__("poll", calls["poll"] + 1),
        should_continue=lambda: False,
        on_shutdown=lambda: None,
    )
    connection = engine.attach_loop_client(first)

    with pytest.raises(ValueError):
        engine.attach_loop_client(EngineLoopClient())
    assert connection.connected()

    second = EngineLoopClient(lambda: None, lambda: False, lambda: None)
    with pytest.raises(RuntimeError):
        engine.attach_loop_client(second)
    assert connection.connected()

    engine.target_fps = 0.0
    engine.run()
    assert calls["poll"] == 1


class _CallbackProbe:
    def __init__(self, result: bool | None = None) -> None:
        self.result = result

    def __call__(self) -> bool | None:
        return self.result


def test_detach_releases_consumed_python_callback_references() -> None:
    engine = EngineCore()
    poll = _CallbackProbe()
    should_continue = _CallbackProbe(False)
    shutdown = _CallbackProbe()
    callback_refs = [
        weakref.ref(poll),
        weakref.ref(should_continue),
        weakref.ref(shutdown),
    ]

    client = EngineLoopClient(poll, should_continue, shutdown)
    del poll, should_continue, shutdown
    connection = engine.attach_loop_client(client)
    gc.collect()
    assert all(callback_ref() is not None for callback_ref in callback_refs)

    connection.detach()
    gc.collect()
    assert all(callback_ref() is None for callback_ref in callback_refs)


def test_shutdown_is_idempotent_and_rejects_later_loop_use() -> None:
    engine = EngineCore()

    assert engine.shutdown()
    assert engine.shutdown()
    assert not engine.tick_and_render(0.0)

    client = EngineLoopClient(lambda: None, lambda: False, lambda: None)
    with pytest.raises(RuntimeError, match="after EngineCore shutdown"):
        engine.attach_loop_client(client)
    with pytest.raises(RuntimeError, match="after shutdown"):
        engine.run()

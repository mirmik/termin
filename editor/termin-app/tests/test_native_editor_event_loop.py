from types import SimpleNamespace
from unittest.mock import Mock, call, patch

import pytest

from termin.base.profiler import Profiler
from termin.editor_native import event_loop
from termin.editor_native.editor_session import EditorSession


@pytest.fixture
def services():
    session = EditorSession()
    yield SimpleNamespace(
        session=session,
        engine=Mock(last_frame_rendered=False),
        capture_profiler=Profiler.instance(),
        window_manager=Mock(has_pending_events=False, render_ready=False, poll_events=Mock(return_value=(True, 0))),
        executor=Mock(has_pending=False, process_pending=Mock(return_value=0)),
        host=Mock(),
        project_file_watcher=Mock(next_deadline=None),
        scene_structure_observer=Mock(pending=False),
        spacemouse=Mock(),
        framegraph_debugger=Mock(needs_polling=False),
        frame_profiler=Mock(needs_polling=False),
        profiler_panel=Mock(root=SimpleNamespace(visible=False)),
        editor_log_capture=Mock(has_pending=False, drain=Mock(return_value=False)),
        game_mode_controller=Mock(model=Mock(is_game_mode=False)),
        editor_viewport=Mock(needs_update=False),
        window=Mock(should_close=Mock(return_value=False)),
        lighting_bake=Mock(next_deadline=None),
    )
    session.prepare_engine_shutdown()
    session.close()


@pytest.fixture
def interrupt(monkeypatch):
    controller = Mock(consume=Mock(return_value=False))
    monkeypatch.setattr(event_loop, "TerminalInterruptController", lambda wake: controller)
    return controller


@pytest.fixture
def client(services, interrupt):
    event_loop.attach_native_editor_event_loop(**vars(services), frame_limit=0)
    services.engine.attach_loop_client.assert_called_once()
    client, = services.engine.attach_loop_client.call_args.args
    # The native client's callbacks hold the engine. Drop the mock's reference back to it.
    services.engine.reset_mock()
    return client


def test_session_connects_wakeups_and_detaches_before_closing_interrupt(client, services, interrupt):
    manager = services.window_manager
    sources = (services.executor, services.project_file_watcher, services.editor_log_capture, services.spacemouse)
    interrupt.install.assert_called_once_with()
    client.wait_until(2.5)
    manager.wait_until.assert_called_once_with(2.5)
    client.wake()
    manager.wake.assert_called_once_with()
    for source in sources:
        source.set_wakeup.assert_called_once_with(manager.wake)

    cleanup = Mock()
    cleanup.attach_mock(services.engine.attach_loop_client.return_value.detach, "detach")
    cleanup.attach_mock(interrupt.close, "close")
    services.session.prepare_engine_shutdown()
    assert cleanup.mock_calls == [call.detach(), call.close()]
    for source in sources:
        source.set_wakeup.assert_called_with(None)


def test_interrupt_stops_before_polling_services(client, services, interrupt):
    assert client.should_continue()
    interrupt.consume.return_value = True
    client.poll_events()
    services.window_manager.poll_events.assert_not_called()
    services.game_mode_controller.model.refresh_primary_scene.assert_not_called()
    services.window.set_should_close.assert_called_once_with(True)
    services.window.should_close.return_value = True
    assert not client.should_continue()


@pytest.mark.parametrize(("limit", "frames"), [("2", 2), ("-3", 0), ("invalid", 0)])
def test_smoke_limit_drives_input_camera_and_composition(engine, services, interrupt, monkeypatch, limit, frames):
    monkeypatch.setenv("TERMIN_EDITOR_NATIVE_SMOKE_FRAMES", limit)
    services.engine = engine
    engine.target_fps = 0.0
    manager = services.window_manager
    # Bound a broken loop even if it never reaches the close callback.
    manager.poll_events.side_effect = [(True, 0)] * 3
    manager.wait_until.side_effect = lambda deadline: engine.stop()
    services.window.set_should_close.side_effect = lambda close: engine.stop()
    clock = SimpleNamespace(monotonic=lambda: manager.poll_events.call_count * 0.125)
    monkeypatch.setattr(event_loop, "time", clock)

    trace = Mock()
    trace.attach_mock(services.spacemouse.poll, "input")
    trace.attach_mock(services.editor_viewport.update, "camera")
    trace.attach_mock(manager.render_requested, "compose")
    trace.attach_mock(services.window.set_should_close, "stop")
    event_loop.attach_native_editor_event_loop(**vars(services))
    engine.run()
    services.session.prepare_engine_shutdown()

    if not frames:
        assert trace.mock_calls == [call.input()]
        manager.wait_until.assert_called_once_with(None)
        return
    assert trace.mock_calls == [
        call.input(), call.camera(0.0), call.compose(),
        call.input(), call.camera(0.125), call.compose(), call.stop(True),
    ]
    for poll in (services.project_file_watcher.poll, services.game_mode_controller.model.refresh_primary_scene,
                 services.scene_structure_observer.poll, services.editor_log_capture.drain):
        assert poll.call_count == frames
    services.framegraph_debugger.update.assert_not_called()
    services.frame_profiler.update.assert_not_called()


def test_idle_has_no_periodic_deadline_even_in_play_mode(client, services):
    for playing, now in ((False, 1.0), (True, 60.0), (True, 3600.0)):
        services.game_mode_controller.model.is_game_mode = playing
        plan = client.plan_work(now)
        assert not (plan.immediate_work or plan.frame_requested or plan.continuous_update)
        assert plan.next_deadline is None
    services.editor_viewport.needs_update = True
    assert client.plan_work(3601.0).continuous_update
    services.editor_viewport.needs_update = False
    services.window_manager.render_ready = True
    plan = client.plan_work(3602.0)
    assert plan.frame_requested and not plan.continuous_update


@pytest.mark.parametrize(("source", "field"), [
    ("executor", "has_pending"),
    ("editor_log_capture", "has_pending"),
    ("window_manager", "has_pending_events"),
    ("scene_structure_observer", "pending"),
])
def test_pending_work_only_requests_service_polling(client, services, source, field):
    with patch.object(vars(services)[source], field, True):
        plan = client.plan_work(1.0)
        assert plan.immediate_work and not plan.frame_requested and not plan.continuous_update
    assert not client.plan_work(1.0).immediate_work


def test_earliest_deadline_follows_watcher_debounce_and_lighting_completion(client, services):
    watcher, job = services.project_file_watcher, services.lighting_bake
    watcher.has_pending = True
    watcher.next_deadline = 10.5
    job.next_deadline = 10.8
    plan = client.plan_work(10.0)
    assert plan.next_deadline == 10.5
    assert not (plan.immediate_work or plan.frame_requested or plan.continuous_update)
    watcher.next_deadline = 11.0
    assert client.plan_work(10.2).next_deadline == 10.8
    client.poll_events()
    job.next_deadline = None
    assert client.plan_work(10.9).next_deadline == 11.0
    client.poll_events()
    job.poll.assert_called_once_with()


def test_profiler_repaint_does_not_schedule_its_own_refresh(client, services):
    services.profiler_panel.root.visible = True
    services.profiler_panel.update.return_value = True
    services.engine.last_frame_rendered = True
    client.after_frame()
    assert client.plan_work(1.0).immediate_work
    client.poll_events()
    services.engine.last_frame_rendered = False
    client.after_frame()
    assert not client.plan_work(1.1).immediate_work
    client.poll_events()
    services.framegraph_debugger.update.assert_called_once_with(frame_completed=True)
    services.frame_profiler.update.assert_called_once_with()
    services.profiler_panel.update.assert_called_once_with()
    assert client.plan_work(10.0).next_deadline is None


def test_remote_debug_polling_stops_when_closed(client, services, monkeypatch):
    clock = Mock(return_value=10.0)
    monkeypatch.setattr(event_loop, "time", SimpleNamespace(monotonic=clock))
    services.frame_profiler.needs_polling = True
    assert client.plan_work(10.0).next_deadline == 10.0
    client.poll_events()
    assert client.plan_work(10.0).next_deadline == pytest.approx(10.1)
    clock.return_value = 10.05
    client.poll_events()
    services.framegraph_debugger.update.assert_called_once_with(frame_completed=False)
    services.frame_profiler.update.assert_called_once_with()
    services.frame_profiler.needs_polling = False
    services.framegraph_debugger.needs_polling = True
    clock.return_value = 10.1
    assert client.plan_work(10.1).next_deadline == pytest.approx(10.1)
    client.poll_events()
    assert services.framegraph_debugger.update.call_count == 2
    services.framegraph_debugger.needs_polling = False
    assert client.plan_work(10.1).next_deadline is None

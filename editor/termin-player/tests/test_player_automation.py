from __future__ import annotations

import threading
from concurrent.futures import ThreadPoolExecutor
from queue import Queue
from unittest.mock import Mock

import pytest

from termin.mcp import PythonScriptExecutor
from termin.player import mcp_server


def _start(monkeypatch, executor, server, wakeup):
    monkeypatch.setattr(
        mcp_server, "start_player_mcp_server", lambda *args, **kwargs: (executor, server),
    )
    return mcp_server.PlayerAutomation(
        object(), explicit=True, manifest_options={}, wakeup=wakeup,
    )


def test_disabled_automation_never_wakes(monkeypatch):
    monkeypatch.setenv("TERMIN_PLAYER_MCP", "0")
    wakeup = Mock()
    automation = mcp_server.PlayerAutomation(
        object(), explicit=False, manifest_options={}, wakeup=wakeup,
    )
    assert automation.process_pending() == 0
    automation.close()
    wakeup.assert_not_called()


def test_bounded_drain_rearms_only_for_backlog(monkeypatch):
    owner = threading.get_ident()
    executions = []
    executor = PythonScriptExecutor(lambda: {"record": lambda: executions.append(threading.get_ident())})
    notifications = Queue()
    automation = _start(monkeypatch, executor, Mock(), lambda: notifications.put(threading.get_ident()))
    assert notifications.empty()

    with ThreadPoolExecutor(max_workers=10) as pool:
        try:
            requests = [
                pool.submit(executor.execute_script_from_any_thread, "record()", timeout=10)
                for _ in range(10)
            ]
            # The native flag coalesces all of these producer notifications.
            for _ in requests:
                assert notifications.get(timeout=5) != owner
            assert not executions
            assert automation.process_pending() == 8
            assert notifications.get_nowait() == owner
            assert automation.process_pending() == 2
            assert notifications.empty()
            assert executions == [owner] * 10
            assert all(request.result(timeout=5).ok for request in requests)
        finally:
            automation.close()


def test_startup_work_and_late_notification_after_close(monkeypatch):
    executor = PythonScriptExecutor(dict)
    queued = threading.Event()
    executor.set_wakeup(queued.set)
    server = Mock()
    wakeup = Mock()

    with ThreadPoolExecutor(max_workers=1) as pool:
        request = pool.submit(executor.execute_script_from_any_thread, "print('never')", timeout=10)
        try:
            assert queued.wait(timeout=5)
            automation = _start(monkeypatch, executor, server, wakeup)
            wakeup.assert_called_once_with()
            # Simulate a producer paused after copying the callback outside the queue lock.
            late_notification = executor._wakeup
            automation.close()
            automation.close()
            assert request.result(timeout=5).error == "Python executor closed before execution"
            assert automation.process_pending() == 0
            server.stop.assert_called_once_with()
            late_notification()
            wakeup.assert_called_once_with()
        finally:
            executor.close()


def test_failed_initial_notification_unwinds_server_and_waiters(monkeypatch):
    executor = PythonScriptExecutor(dict)
    queued = threading.Event()
    executor.set_wakeup(queued.set)
    server = Mock()

    with ThreadPoolExecutor(max_workers=1) as pool:
        request = pool.submit(executor.execute_script_from_any_thread, "print('never')", timeout=10)
        try:
            assert queued.wait(timeout=5)
            wakeup = Mock(side_effect=RuntimeError("notification failed"))
            with pytest.raises(RuntimeError, match="notification failed"):
                _start(monkeypatch, executor, server, wakeup)
            server.stop.assert_called_once_with()
            assert request.result(timeout=5).error == "Python executor closed before execution"
        finally:
            executor.close()

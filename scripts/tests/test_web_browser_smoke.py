from __future__ import annotations

from contextlib import nullcontext
import importlib.util
from pathlib import Path
from unittest.mock import Mock, call

import pytest


SCRIPT = (
    Path(__file__).resolve().parents[2]
    / "platform"
    / "termin-web-core"
    / "tests"
    / "browser_smoke.py"
)
SPEC = importlib.util.spec_from_file_location("termin_web_browser_smoke", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
browser_smoke = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(browser_smoke)


def test_navigation_reports_unreadable_offline_file_immediately():
    devtools = Mock(next_id=7)
    devtools._receive_json.return_value = {"id": 7, "result": {"errorText": "net::ERR_FILE_NOT_FOUND"}}
    url = "file:///tmp/isolated/chart.html"
    with pytest.raises(RuntimeError, match="net::ERR_FILE_NOT_FOUND") as error:
        browser_smoke.DevToolsSocket.call(devtools, "Page.navigate", {"url": url})
    assert url in str(error.value)


def test_viewer_navigation_retries_with_a_fresh_url(monkeypatch) -> None:
    class DevTools:
        def __init__(self) -> None:
            self.urls = []

        def call(self, method: str, params: dict) -> dict:
            assert method == "Page.navigate"
            self.urls.append(params["url"])
            return {}

    observed = []

    def wait_for_viewer(devtools, *, expected_url: str):
        del devtools
        observed.append(expected_url)
        if len(observed) == 1:
            raise RuntimeError("transient WebGPU device loss")
        return {"state": "running", "frames": 2}

    monkeypatch.setattr(browser_smoke, "wait_for_viewer", wait_for_viewer)
    devtools = DevTools()

    state = browser_smoke.navigate_to_viewer(
        devtools, "http://127.0.0.1:9000/viewer.html"
    )

    assert state == {"state": "running", "frames": 2}
    assert devtools.urls == [
        "http://127.0.0.1:9000/viewer.html?gate_attempt=1",
        "http://127.0.0.1:9000/viewer.html?gate_attempt=2",
    ]
    assert observed == devtools.urls


@pytest.mark.parametrize("failure", [False, True])
def test_chromium_flushes_its_profile_before_cleanup(monkeypatch, failure):
    order = Mock()
    process = order.process
    process.wait.return_value = 0
    monkeypatch.setattr(browser_smoke, "available_port", lambda: 1234)
    monkeypatch.setattr(browser_smoke, "find_browser", lambda: "chrome")
    monkeypatch.setattr(browser_smoke, "wait_for_page", lambda port, url: {"webSocketDebuggerUrl": "ws://test"})
    monkeypatch.setattr(browser_smoke, "DevToolsSocket", lambda url: order.socket)
    profiles = []

    def launch(args, **kwargs):
        profile = next(arg.split("=", 1)[1] for arg in args if arg.startswith("--user-data-dir="))
        profiles.append(Path(profile))
        return nullcontext(process)

    monkeypatch.setattr(browser_smoke.subprocess, "Popen", launch)
    expected = pytest.raises(ValueError, match="bad page") if failure else nullcontext()
    with expected, browser_smoke.chromium_page("--headless=new"):
        assert profiles[0].is_dir()
        if failure:
            raise ValueError("bad page")
    assert order.mock_calls[-3:] == [
        call.socket.call("Browser.close"), call.socket.close(), call.process.wait(timeout=10)
    ]
    assert not profiles[0].exists()


def test_script_failure_reports_the_error_and_stack_without_devtools_metadata():
    devtools = Mock()
    devtools.call.return_value = {"exceptionDetails": {
        "text": "Uncaught", "scriptId": "78", "exception": {"description": "Error: bad link\n    at check (links.js:5)"},
    }}
    with pytest.raises(RuntimeError) as error:
        browser_smoke.evaluate(devtools, "check()")
    assert str(error.value) == "Page script failed: Error: bad link\n    at check (links.js:5)"

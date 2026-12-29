"""Tests for the editor-owned MCP stdio broker."""

import json
import queue
import runpy
import subprocess
import sys
import threading
from contextlib import contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import pytest

from termin.editor_core.mcp_contract import editor_mcp_tool_schemas


REPOSITORY_ROOT = Path(__file__).resolve().parents[3]
HELPER = REPOSITORY_ROOT / "scripts" / "termin-editor-mcp"


def test_broker_imports_without_site_packages() -> None:
    result = subprocess.run(
        [
            sys.executable, "-I", "-S", "-c",
            "import runpy, sys; "
            "runpy.run_path(sys.argv[1]); "
            "assert 'termin.base' not in sys.modules; "
            "print(sys.executable)",
            str(HELPER),
        ],
        capture_output=True,
        text=True,
        timeout=10,
    )
    assert result.returncode == 0, result.stderr
    assert Path(result.stdout.strip()) == Path(sys.executable)


class _EditorEndpoint:
    def __init__(self, token: str, *, tool_result: dict[str, object] | None = None) -> None:
        self.token = token
        self.tool_result = tool_result
        self.requests: list[dict[str, object]] = []

    @property
    def methods(self):
        return [request["method"] for request in self.requests]

    def create_server(self) -> ThreadingHTTPServer:
        endpoint = self

        class Handler(BaseHTTPRequestHandler):
            def do_POST(self) -> None:
                assert self.headers["Authorization"] == f"Bearer {endpoint.token}"
                length = int(self.headers["Content-Length"])
                request = json.loads(self.rfile.read(length))
                endpoint.requests.append(request)

                method = request["method"]
                if method == "tools/call":
                    result = endpoint.tool_result if endpoint.tool_result is not None else {
                        "content": [{"type": "text", "text": "editor result\n"}],
                        "isError": False,
                    }
                elif method == "ping":
                    result = {}
                else:
                    self.send_response(204)
                    self.end_headers()
                    return

                body = json.dumps({"jsonrpc": "2.0", "id": request["id"], "result": result}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, fmt: str, *args: object) -> None:
                pass

        try:
            return ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        except PermissionError as exc:
            pytest.skip(f"local loopback listener is unavailable: {exc}")


class _BrokerProcess:
    def __init__(
        self,
        session_file: Path | None = None,
        *,
        registry_dir: Path | None = None,
        project: Path | None = None,
        instance_id: str | None = None,
        strict_project: bool = False,
    ) -> None:
        args = [sys.executable, str(HELPER)]
        if session_file is not None:
            args.extend(["--session", str(session_file)])
        if registry_dir is not None:
            args.extend(["--registry", str(registry_dir)])
        if project is not None:
            args.extend(["--project", str(project)])
        if instance_id is not None:
            args.extend(["--instance", instance_id])
        if strict_project:
            args.append("--strict-project")
        args.append("serve")
        self.process = subprocess.Popen(
            args,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
        )
        assert self.process.stdin is not None
        assert self.process.stdout is not None
        self._responses: queue.Queue[str] = queue.Queue()
        self._reader = threading.Thread(target=self._read_stdout, daemon=True)
        self._reader.start()

    def request(self, payload: dict[str, object]) -> dict[str, object]:
        self.notify(payload)
        return json.loads(self._responses.get(timeout=5.0))

    def notify(self, payload: dict[str, object]) -> None:
        assert self.process.stdin is not None
        self.process.stdin.write(json.dumps(payload) + "\n")
        self.process.stdin.flush()

    def execute(self, marker: str, request_id: str | int = 2):
        return self.request({
            "jsonrpc": "2.0", "id": request_id, "method": "tools/call",
            "params": {"name": "execute_python_script", "arguments": {"script": f"print({marker!r})"}},
        })

    def close(self) -> str:
        self.process.stdin.close()
        assert self.process.wait(timeout=5.0) == 0
        self._reader.join(timeout=2.0)
        assert not self._reader.is_alive()
        assert self._responses.empty(), "Unexpected output on the broker's stdout"
        return self.process.stderr.read()

    def _read_stdout(self) -> None:
        for line in self.process.stdout:
            self._responses.put(line)


@contextmanager
def _editor(path: Path, project: Path | None = None, *, token=None, tool_result=None):
    """Leave the descriptor on disk after shutdown, as in an unclean editor exit."""
    endpoint = _EditorEndpoint(token or f"{path.stem}-token", tool_result=tool_result)
    with endpoint.create_server() as server:
        host, port = server.server_address
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps({
            "instance_id": f"{path.stem}-instance", "pid": 123,
            "project_path": str(project) if project is not None else None,
            "started_at": 1.0, "url": f"http://{host}:{port}/mcp", "token": endpoint.token,
        }), encoding="utf-8")
        # shutdown() waits for the next poll, by default half a second per endpoint.
        thread = threading.Thread(target=server.serve_forever, kwargs={"poll_interval": 0.02}, daemon=True)
        thread.start()
        try:
            yield endpoint
        finally:
            server.shutdown()
            thread.join(timeout=2.0)


@contextmanager
def _broker(*args, initialize=True, expected_error=None, **kwargs):
    broker = _BrokerProcess(*args, **kwargs)
    with broker.process:
        try:
            if initialize:
                _initialize(broker)
            yield broker
            stderr = broker.close()
            if expected_error is None:
                assert stderr == ""
            else:
                assert expected_error in stderr
        finally:
            if broker.process.poll() is None:
                broker.process.kill()


def _initialize(broker: _BrokerProcess) -> None:
    response = broker.request(
        {
            "jsonrpc": "2.0",
            "id": 1,
            "method": "initialize",
            "params": {
                "protocolVersion": "2025-11-25",
                "capabilities": {},
                "clientInfo": {"name": "test-client", "version": "1.0"},
            },
        }
    )
    assert response["result"]["protocolVersion"] == "2025-11-25"
    assert response["result"]["capabilities"] == {"tools": {"listChanged": False}}
    broker.notify({"jsonrpc": "2.0", "method": "notifications/initialized"})


def test_two_brokers_keep_explicit_editor_sessions_isolated(tmp_path: Path):
    first_session = tmp_path / "first.json"
    second_session = tmp_path / "second.json"
    with _editor(first_session) as first, _editor(second_session) as second:
        with _broker(first_session) as first_broker, _broker(second_session) as second_broker:
            # Listing tools is local to the broker even with a running editor.
            listed = first_broker.request({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
            assert listed["result"]["tools"] == editor_mcp_tool_schemas()
            assert first_broker.execute("first", "first-call")["result"]["isError"] is False
            assert second_broker.execute("second", "second-call")["result"]["isError"] is False
            assert first.methods == second.methods == ["tools/call"]
            assert first.requests[0]["params"]["arguments"]["script"] == "print('first')"
            assert second.requests[0]["params"]["arguments"]["script"] == "print('second')"


@pytest.mark.parametrize(
    ("relative_project", "strict_project"), [(".", False), (".", True), ("test-projects/showcase", False)],
    ids=["exact", "strict", "nested-under-workspace"],
)
def test_registry_broker_selects_user_editor_by_project(tmp_path: Path, relative_project, strict_project):
    registry = tmp_path / "registry"
    workspace = tmp_path / "workspace"
    project = workspace / relative_project
    project.mkdir(parents=True)
    with (
        _editor(registry / "first.json", project) as first,
        _editor(registry / "second.json", tmp_path / "unrelated") as second,
        _broker(registry_dir=registry, project=workspace, strict_project=strict_project) as broker,
    ):
        assert broker.execute("selected-project")["result"]["isError"] is False
        discovery = [] if strict_project else ["ping"]
        assert first.methods == [*discovery, "tools/call"]
        assert first.requests[-1]["params"]["arguments"]["script"] == "print('selected-project')"
        assert second.methods == discovery


@pytest.mark.parametrize("explicit_session", [False, True])
def test_strict_project_rejects_another_editor_before_forwarding(tmp_path: Path, explicit_session: bool):
    registry = tmp_path / "registry"
    project = tmp_path / "project"
    other_project = project / "other-project"
    other_project.mkdir(parents=True)
    session_file = registry / "other.json"
    with _editor(session_file, other_project) as endpoint, _broker(
        session_file if explicit_session else None, registry_dir=registry,
        project=project, strict_project=True, expected_error="No editor matches project",
    ) as broker:
        rejected = broker.execute("wrong project")
        assert rejected["error"]["code"] == -32050
        assert "No editor matches project" in rejected["error"]["data"]["detail"]
        assert endpoint.requests == []


@pytest.mark.parametrize("live_matches", [True, False], ids=["matching", "only-reachable-fallback"])
def test_registry_broker_ignores_stale_descriptor(tmp_path: Path, live_matches: bool):
    registry = tmp_path / "registry"
    project = tmp_path / "project"
    live_project = project if live_matches else tmp_path / "other"
    stale = registry / "stale.json"
    with _editor(registry / "live.json", live_project) as endpoint:
        with _editor(stale, project):
            pass
        with _broker(registry_dir=registry, project=project) as broker:
            assert broker.execute("live")["result"]["isError"] is False
            assert endpoint.methods == ["ping", "tools/call"]
            assert stale.exists()


@pytest.mark.parametrize("strict_project", [False, True])
def test_registry_broker_reports_ambiguity_for_two_live_editors_of_one_project(tmp_path: Path, strict_project):
    registry = tmp_path / "registry"
    project = tmp_path / "project"
    with (
        _editor(registry / "first.json", project) as first,
        _editor(registry / "second.json", project) as second,
        _broker(
            registry_dir=registry, project=project, strict_project=strict_project,
            expected_error="Multiple editor instances",
        ) as broker,
    ):
        error = broker.execute("ambiguous")["error"]
        assert error["code"] == -32050
        detail = error["data"]["detail"]
        assert "Multiple editor instances" in detail
        assert "first-instance" in detail
        assert "second-instance" in detail
        assert first.methods == second.methods == ["ping"]


def test_registry_broker_can_select_one_instance_explicitly(tmp_path: Path):
    registry = tmp_path / "registry"
    project = tmp_path / "project"
    with (
        _editor(registry / "first.json", project) as first,
        _editor(registry / "second.json", project) as second,
        _broker(registry_dir=registry, project=project, instance_id="second-instance") as broker,
    ):
        assert broker.execute("second")["result"]["isError"] is False
        assert first.requests == []
        assert second.requests[0]["params"]["arguments"]["script"] == "print('second')"


def test_sessions_command_lists_reachability_without_tokens(tmp_path: Path):
    registry = tmp_path / "registry"
    project = tmp_path / "project"
    session = registry / "listed.json"
    with _editor(session, project, token="secret-token"):
        completed = subprocess.run(
            [sys.executable, str(HELPER), "--registry", str(registry), "sessions"],
            check=True, capture_output=True, text=True, encoding="utf-8", timeout=10.0,
        )
        assert json.loads(completed.stdout) == [{
            "instanceId": "listed-instance", "pid": 123, "projectPath": str(project),
            "startedAt": 1.0, "sessionFile": str(session), "reachable": True,
        }]
        assert "secret-token" not in completed.stdout


def test_stdio_broker_enforces_lifecycle_and_negotiates_version(tmp_path: Path):
    with _broker(tmp_path / "missing-session.json", initialize=False) as broker:
        before_initialize = broker.request({"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}})
        assert before_initialize["error"] == {
            "code": -32002,
            "message": "Server not initialized",
        }

        initialized = broker.request(
            {
                "jsonrpc": "2.0",
                "id": 2,
                "method": "initialize",
                "params": {
                    "protocolVersion": "2099-01-01",
                    "capabilities": {},
                    "clientInfo": {"name": "future-client", "version": "1.0"},
                },
            }
        )
        assert initialized["result"]["protocolVersion"] == "2025-11-25"

        before_ready = broker.request({"jsonrpc": "2.0", "id": 3, "method": "tools/list", "params": {}})
        assert before_ready["error"]["code"] == -32002

        broker.notify({"jsonrpc": "2.0", "method": "notifications/initialized"})
        listed = broker.request({"jsonrpc": "2.0", "id": 4, "method": "tools/list", "params": {}})
        assert listed["result"]["tools"] == editor_mcp_tool_schemas()


def test_stdio_broker_reports_unavailable_and_reconnects(tmp_path: Path):
    session_file = tmp_path / "editor-session.json"
    with _broker(session_file, expected_error="Session file not found") as broker:
        unavailable = broker.execute("before editor", 3)["error"]
        assert unavailable["code"] == -32050
        assert unavailable["message"] == "Termin Editor is unavailable"
        assert unavailable["data"]["sessionFile"] == str(session_file)

        with _editor(session_file, token="initial-token") as endpoint:
            result = broker.execute("after editor", 4)["result"]
            assert result["content"] == [{"type": "text", "text": "editor result\n"}]
            assert endpoint.methods == ["tools/call"]

        stopped = broker.execute("during restart", 5)["error"]
        assert stopped["code"] == -32050
        assert stopped["message"] == "Termin Editor is unavailable"

        with _editor(session_file, token="replacement-token") as replacement:
            result = broker.execute("after restart", 6)["result"]
            assert result["content"] == [{"type": "text", "text": "editor result\n"}]
            assert replacement.methods == ["tools/call"]


def test_cli_reports_structured_tool_error_without_text_output(tmp_path: Path) -> None:
    session_file = tmp_path / "session.json"
    with _editor(session_file, tool_result={
        "content": [{"type": "text", "text": ""}],
        "structuredContent": {"ok": False, "output": "", "error": "Timed out waiting for main thread"},
        "isError": True,
    }):
        completed = subprocess.run(
            [sys.executable, str(HELPER), "--session", str(session_file), "exec", "pass"],
            capture_output=True, text=True, encoding="utf-8", timeout=10.0,
        )
        assert completed.returncode == 1
        assert completed.stdout == ""
        assert completed.stderr == "Timed out waiting for main thread\n"


@pytest.mark.parametrize(
    ("response", "exit_code", "stdout", "stderr"),
    [
        ({"result": {"content": [], "isError": True,
                     "structuredContent": {"error": "Cannot execute script"}}},
         1, "", "Cannot execute script\n"),
        ({"result": {"content": [{"type": "text", "text": "traceback\n"}], "isError": True}},
         1, "traceback\n", ""),
        ({"result": {"content": [{"type": "text", "text": "hello\n"}], "isError": False}},
         0, "hello\n", ""),
        ({"error": {"code": -32050, "message": "Editor unavailable"}},
         1, "", '{\n  "code": -32050,\n  "message": "Editor unavailable"\n}\n'),
        ({"result": {"ok": False, "output": "partial\n", "error": "Execution failed"}},
         1, "partial\n", "Execution failed\n"),
        ({"result": {"ok": True, "output": "success\n", "error": None}},
         0, "success\n", ""),
    ],
)
def test_cli_response_output_channels(response, exit_code, stdout, stderr, capsys, monkeypatch) -> None:
    # run_path loads the CLI without executing main; keep its import-path setup
    # local to this test process so unrelated suites retain their original path.
    monkeypatch.setattr(sys, "path", list(sys.path))
    namespace = runpy.run_path(str(HELPER))
    assert namespace["_print_response"](response) == exit_code
    captured = capsys.readouterr()
    assert captured.out == stdout
    assert captured.err == stderr

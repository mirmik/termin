"""Main-thread Python execution service for MCP diagnostics."""

from __future__ import annotations

import code
import contextlib
import io
import threading
import traceback
from collections import deque
from collections.abc import Callable
from dataclasses import dataclass

from termin.base import log


@dataclass(frozen=True)
class PythonExecutionResult:
    ok: bool
    output: str
    wants_more: bool = False
    error: str | None = None


@dataclass
class _ExecutionRequest:
    script: str
    done: threading.Event
    result: PythonExecutionResult | None = None
    state: str = "queued"


class PythonScriptExecutor:
    """Executes Python snippets against a live process namespace.

    External callers enqueue work from their own threads. The owner loop calls
    ``process_pending()`` on the main thread, keeping scene/UI/native access in
    the same thread as the rest of the runtime.
    """

    def __init__(
        self,
        context_provider: Callable[[], dict[str, object | None]],
        *,
        log_prefix: str = "PythonScriptExecutor",
        compile_filename: str = "<termin-mcp>",
    ) -> None:
        self._context_provider = context_provider
        self._log_prefix = log_prefix
        self._compile_filename = compile_filename
        self._console = code.InteractiveConsole(locals={})
        self._main_thread_id = threading.get_ident()
        self._pending: deque[_ExecutionRequest] = deque()
        self._pending_lock = threading.Lock()
        self._closed = False
        self._context_released = False
        self._wakeup: Callable[[], None] | None = None

    def set_wakeup(self, callback: Callable[[], None] | None) -> None:
        """Install a lifetime-safe notification; it must not execute queued work."""
        with self._pending_lock:
            self._wakeup = None if self._closed else callback
            notify = self._wakeup if self._pending else None
        if notify is not None:
            notify()

    @property
    def has_pending(self) -> bool:
        """Non-consuming readiness, including backlog left by a bounded drain."""
        with self._pending_lock:
            return bool(self._pending)

    def execute_repl_line(self, text: str) -> PythonExecutionResult:
        with self._pending_lock:
            if self._closed:
                return PythonExecutionResult(
                    ok=False,
                    output="",
                    error="Python executor is closed",
                )
        if not text.strip() and not self._console.buffer:
            return PythonExecutionResult(ok=True, output="")

        self._refresh_context()
        stdout = io.StringIO()
        try:
            with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stdout):
                wants_more = self._console.push(text)
        except Exception:
            log.error(f"[{self._log_prefix}] internal console execution failure", exc_info=True)
            return PythonExecutionResult(
                ok=False,
                output=stdout.getvalue(),
                error="Internal console error; see log.",
            )

        return PythonExecutionResult(
            ok=True,
            output=stdout.getvalue(),
            wants_more=wants_more,
        )

    def execute_script(self, script: str) -> PythonExecutionResult:
        with self._pending_lock:
            if self._closed:
                return PythonExecutionResult(
                    ok=False,
                    output="",
                    error="Python executor is closed",
                )
        if not script.strip():
            return PythonExecutionResult(ok=True, output="")

        self._refresh_context()
        stdout = io.StringIO()
        try:
            compiled = compile(script, self._compile_filename, "exec")
            with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stdout):
                exec(compiled, self._console.locals)
        except BaseException as exc:
            tb = traceback.format_exc()
            log.error(f"[{self._log_prefix}] script execution failed: {exc}")
            output = stdout.getvalue()
            if output and not output.endswith("\n"):
                output += "\n"
            return PythonExecutionResult(
                ok=False,
                output=output + tb,
                error=f"{type(exc).__name__}: {exc}",
            )

        return PythonExecutionResult(ok=True, output=stdout.getvalue())

    def execute_script_from_any_thread(
        self,
        script: str,
        *,
        timeout: float | None = 30.0,
    ) -> PythonExecutionResult:
        if threading.get_ident() == self._main_thread_id:
            return self.execute_script(script)

        request = _ExecutionRequest(script=script, done=threading.Event())
        with self._pending_lock:
            if self._closed:
                return PythonExecutionResult(
                    ok=False,
                    output="",
                    error="Python executor is closed",
                )
            self._pending.append(request)
            notify = self._wakeup

        if notify is not None:
            try:
                notify()
            except Exception:
                log.error(f"[{self._log_prefix}] failed to wake owner loop", exc_info=True)
                with self._pending_lock:
                    if request.state == "queued":
                        self._pending.remove(request)
                        request.state = "cancelled"
                        request.result = PythonExecutionResult(
                            ok=False, output="", error="Failed to wake owner loop"
                        )
                        request.done.set()

        if request.done.wait(timeout=timeout):
            return self._request_result(request)

        with self._pending_lock:
            if request.state == "queued":
                request.state = "cancelled"
                self._pending.remove(request)
                request.done.set()
                log.error(
                    f"[{self._log_prefix}] script execution timed out waiting for main thread; "
                    "cancelled before execution"
                )
                return PythonExecutionResult(
                    ok=False,
                    output="",
                    error="Timed out waiting for main thread",
                )

        # The main thread claimed the request concurrently with the timeout.
        # Waiting for that already-started execution avoids returning a timeout
        # and then allowing the caller's script to mutate state later.
        log.warning(
            f"[{self._log_prefix}] script execution deadline elapsed after main-thread claim; "
            "waiting for the started request to finish"
        )
        request.done.wait()
        return self._request_result(request)

    def process_pending(self, *, limit: int = 8) -> int:
        processed = 0
        while processed < limit:
            with self._pending_lock:
                if not self._pending:
                    break
                request = self._pending.popleft()
                if request.state == "cancelled":
                    continue
                if request.state != "queued":
                    log.error(
                        f"[{self._log_prefix}] pending request entered invalid state {request.state}"
                    )
                    continue
                request.state = "executing"
            try:
                request.result = self.execute_script(request.script)
            finally:
                request.state = "completed"
                request.done.set()
            processed += 1
        return processed

    def close(self) -> None:
        """Reject new work, cancel queued requests, and release the host namespace."""
        release_context = False
        warn_deferred_release = False
        with self._pending_lock:
            if not self._closed:
                self._closed = True
                self._wakeup = None
                while self._pending:
                    request = self._pending.popleft()
                    if request.state != "queued":
                        log.error(
                            f"[{self._log_prefix}] close encountered invalid pending "
                            f"request state {request.state}"
                        )
                        continue
                    request.state = "cancelled"
                    request.result = PythonExecutionResult(
                        ok=False,
                        output="",
                        error="Python executor closed before execution",
                    )
                    request.done.set()

            if not self._context_released:
                if threading.get_ident() == self._main_thread_id:
                    self._context_released = True
                    release_context = True
                else:
                    warn_deferred_release = True

        if warn_deferred_release:
            log.warning(
                f"[{self._log_prefix}] executor closed away from its owner thread; "
                "persistent context release is deferred until owner-thread close or object destruction"
            )
        if release_context:
            self._console.resetbuffer()
            self._console.locals.clear()
            self._context_provider = lambda: {}

    def _request_result(self, request: _ExecutionRequest) -> PythonExecutionResult:
        if request.result is None:
            log.error(f"[{self._log_prefix}] script execution completed without a result")
            return PythonExecutionResult(
                ok=False,
                output="",
                error="Execution completed without a result",
            )
        return request.result

    def _refresh_context(self) -> None:
        # Build helpers from the current host context, never from a previous script's bindings.
        namespace = self._context_provider().copy()
        self._add_common_context(namespace)
        self._add_runtime_context(namespace)
        self._console.locals.update(namespace)

    def _add_common_context(self, namespace: dict[str, object | None]) -> None:
        try:
            import termin
            from termin.geombase import GeneralPose3, Pose3, Quat, Vec3, Vec4
        except Exception as exc:
            log.warning(f"[{self._log_prefix}] common Termin MCP context is incomplete: {exc}")
            return

        namespace["termin"] = termin
        namespace["Vec3"] = Vec3
        namespace["Vec4"] = Vec4
        namespace["Quat"] = Quat
        namespace["Pose3"] = Pose3
        namespace["GeneralPose3"] = GeneralPose3

    def _add_runtime_context(self, namespace: dict[str, object | None]) -> None:
        del namespace

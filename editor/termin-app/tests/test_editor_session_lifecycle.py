from functools import partial
import logging

import pytest

from termin.editor_native.editor_session import EditorSession


def test_editor_session_closes_owned_stages_in_reverse_order_exactly_once() -> None:
    events: list[str] = []
    session = EditorSession()
    window = session.begin_stage("window", after_engine_shutdown=True)
    window.add_cleanup("SDL", lambda: events.append("SDL"))
    window.add_cleanup("window manager", lambda: events.append("window manager"))
    loop = session.begin_stage("event loop")
    loop.add_cleanup("terminal interrupt", lambda: events.append("terminal interrupt"))
    loop.add_cleanup("loop connection", lambda: events.append("loop connection"))

    with pytest.raises(RuntimeError, match="prepare_engine_shutdown"):
        session.close()
    session.prepare_engine_shutdown()
    assert events == ["loop connection", "terminal interrupt"]
    session.close()
    session.close()

    assert session.prepared
    assert session.closed
    assert events == ["loop connection", "terminal interrupt", "window manager", "SDL"]


@pytest.mark.parametrize(("failure_stage", "released"), [
    ("UI", ["window"]),
    ("loop", ["UI", "window"]),
    (None, ["loop", "UI", "window"]),
])
def test_initialization_failure_releases_only_completed_stages_around_engine_shutdown(failure_stage, released):
    events = []

    def fail_at_boundary(name):
        if name == failure_stage:
            raise RuntimeError("injected failure")

    def compose(session):
        backend = session.begin_stage("backend", after_engine_shutdown=True)
        backend.add_cleanup("graphics", lambda: events.append("graphics"))
        for name in ("window", "UI", "loop"):
            session.begin_stage(name).add_cleanup(name, partial(events.append, name))
        raise RuntimeError("composition failed")

    with pytest.raises(RuntimeError, match="injected failure" if failure_stage else "composition failed"):
        EditorSession.build(compose, failure_injector=fail_at_boundary, shutdown_engine=lambda: events.append("engine"))
    assert events == [*released, "engine", "graphics"]


def test_editor_session_logs_owner_and_continues_after_cleanup_failure(caplog) -> None:
    events: list[str] = []
    session = EditorSession()
    stage = session.begin_stage("editor UI")
    stage.add_cleanup("earlier object", lambda: events.append("earlier"))

    def fail_cleanup() -> None:
        raise RuntimeError("cleanup exploded")

    stage.add_cleanup("broken observer", fail_cleanup)
    stage.add_cleanup("later object", lambda: events.append("later"))

    with caplog.at_level(logging.ERROR):
        session.prepare_engine_shutdown()
        session.close()

    assert events == ["later", "earlier"]
    assert "stage='editor UI', object='broken observer'" in caplog.text

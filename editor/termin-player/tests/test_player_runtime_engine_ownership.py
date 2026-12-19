import pytest

from termin.player.runtime import PlayerRuntime
from termin.project_modules import runtime_scene


class _BorrowedEngine:
    pass


def test_player_runtime_uses_explicit_borrowed_engine():
    engine = _BorrowedEngine()
    runtime = PlayerRuntime(".", "scene.json", engine=engine)

    assert runtime._ensure_engine_core()
    assert runtime._engine is engine
    assert not runtime._owns_engine


def test_player_runtime_creates_standalone_owned_engine(monkeypatch):
    import termin.engine

    created = []

    class _OwnedEngine:
        def __init__(self):
            created.append(self)

    monkeypatch.setattr(termin.engine, "EngineCore", _OwnedEngine)
    monkeypatch.setattr(termin.engine, "register_default_scene_extensions", lambda: None)
    runtime = PlayerRuntime(".", "scene.json")

    assert runtime._ensure_engine_core()
    assert runtime._engine is created[0]
    assert runtime._owns_engine


@pytest.fixture
def borrowed_engine():
    pytest.importorskip("termin.player._player_native")
    from termin.bootstrap import bootstrap_player, shutdown_player
    from termin.engine import EngineCore

    bootstrap_player()
    engine = EngineCore()
    try:
        yield engine
    finally:
        engine.shutdown()
        shutdown_player()


@pytest.mark.parametrize("background", [True, False])
def test_source_player_loads_modules_before_controller_and_provider(
    monkeypatch, tmp_path, background, borrowed_engine,
):
    from termin.player import runtime as player_runtime

    events = []
    module_runtime = object()

    class _Runtime(PlayerRuntime):
        def _load_modules(self):
            events.append("modules")
            return module_runtime

    def create_controller(project_path, *, log_prefix):
        assert not borrowed_engine.has_runtime_session
        events.append("create")
        return None

    def install_provider(engine, project_path, *, background):
        assert engine.has_runtime_session
        events.append(("provider", engine, project_path, background))

    monkeypatch.setattr(player_runtime, "create_project_world_controller", create_controller)
    monkeypatch.setattr(player_runtime, "close_project_modules", lambda *args, **kwargs: events.append("close") or True)
    monkeypatch.setattr(runtime_scene, "install_project_scene_provider", install_provider)
    if background:
        settings = tmp_path / "project_settings" / "project.json"
        settings.parent.mkdir()
        settings.write_text('{"background_scene_loading": true}', encoding="utf-8")
    for _ in range(2):
        events.clear()
        runtime = _Runtime(tmp_path, "Main.scene", engine=borrowed_engine)
        runtime._start_project_session()
        assert runtime._project_modules_runtime is module_runtime
        runtime.shutdown()
        assert not borrowed_engine.has_runtime_session
        assert events == ["modules", "create", ("provider", borrowed_engine, tmp_path, background), "close"]


def test_failed_start_does_not_end_an_existing_borrowed_session(borrowed_engine):
    from termin.player._player_native import PlayerSession

    assert borrowed_engine.begin_session()
    session = PlayerSession(borrowed_engine)
    with pytest.raises(RuntimeError, match="active RuntimeSession"):
        session.start(lambda: pytest.fail("unexpected module load"), lambda: None)
    assert session.end()
    assert borrowed_engine.has_runtime_session
    assert borrowed_engine.end_session()


def test_provider_failure_ends_borrowed_session_before_closing_modules(monkeypatch, borrowed_engine):
    from termin.player import runtime as player_runtime

    events = []
    module_runtime = object()

    def reject_provider(engine, project_path, *, background):
        assert engine.has_runtime_session
        events.append("provider")
        raise RuntimeError("provider refused")

    def close_modules(modules, *, log_prefix):
        assert modules is module_runtime
        events.append("close modules")
        return True

    monkeypatch.setattr(player_runtime, "create_project_world_controller", lambda *args, **kwargs: None)
    monkeypatch.setattr(player_runtime, "close_project_modules", close_modules)
    monkeypatch.setattr(runtime_scene, "install_project_scene_provider", reject_provider)
    runtime = PlayerRuntime("/project", "Main.scene", engine=borrowed_engine)
    monkeypatch.setattr(runtime, "_load_modules", lambda: module_runtime)

    class Subscription:
        def close(self):
            assert not borrowed_engine.has_runtime_session
            events.append("unsubscribe")

    runtime._prefab_reloads = Subscription()
    runtime._pipeline_reload_binding = Subscription()

    with pytest.raises(RuntimeError, match="provider refused"):
        runtime._start_project_session()
    runtime.shutdown()

    assert events == ["provider", "unsubscribe", "unsubscribe", "close modules"]
    assert runtime._engine is None

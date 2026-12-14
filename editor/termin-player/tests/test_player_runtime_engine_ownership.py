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


def test_source_player_transfers_selected_controller_after_module_publication(monkeypatch):
    import termin.player.runtime as player_runtime

    events = []
    module_runtime = object()
    controller = object()

    class _Engine:
        def begin_session(self, selected):
            events.append(("begin", selected))
            return True

    class _Runtime(PlayerRuntime):
        def _load_modules(self):
            events.append(("modules", None))
            return module_runtime

    def create_controller(project_path, *, log_prefix):
        events.append(("create", (project_path, log_prefix)))
        return controller

    def install_provider(engine, project_path):
        events.append(("provider", (engine, project_path)))

    monkeypatch.setattr(player_runtime, "create_project_world_controller", create_controller)
    monkeypatch.setattr(runtime_scene, "install_project_scene_provider", install_provider)
    runtime = _Runtime("/project", "Main.scene", engine=_Engine())

    runtime._start_project_session()

    assert events == [
        ("modules", None),
        ("create", (runtime.project_path, "[PlayerRuntime]")),
        ("begin", controller),
        ("provider", (runtime._engine, runtime.project_path)),
    ]
    assert runtime._project_modules_runtime is module_runtime
    assert runtime._session_started


def test_provider_failure_ends_borrowed_session_before_closing_modules(monkeypatch):
    from termin.player import runtime as player_runtime

    events = []
    module_runtime = object()

    class _RenderingManager:
        def set_display_factory(self, factory):
            pass

    class _Engine:
        rendering_manager = _RenderingManager()

        def begin_session(self, controller):
            events.append("begin")
            return True

        def end_session(self):
            events.append("end")
            return True

    def reject_provider(engine, project_path):
        events.append("provider")
        raise RuntimeError("provider refused")

    def close_modules(modules, *, log_prefix):
        assert modules is module_runtime
        events.append("close modules")

    monkeypatch.setattr(player_runtime, "create_project_world_controller", lambda *args, **kwargs: None)
    monkeypatch.setattr(player_runtime, "close_project_modules", close_modules)
    monkeypatch.setattr(runtime_scene, "install_project_scene_provider", reject_provider)
    runtime = PlayerRuntime("/project", "Main.scene", engine=_Engine())
    monkeypatch.setattr(runtime, "_load_modules", lambda: module_runtime)

    with pytest.raises(RuntimeError, match="provider refused"):
        runtime._start_project_session()
    runtime.shutdown()

    assert events == ["begin", "provider", "end", "close modules"]
    assert not runtime._session_started
    assert runtime._engine is None

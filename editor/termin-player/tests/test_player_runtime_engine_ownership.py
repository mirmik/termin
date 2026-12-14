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


@pytest.mark.parametrize("background", [True, False])
def test_source_player_transfers_selected_controller_after_module_publication(monkeypatch, tmp_path, background):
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

    def install_provider(engine, project_path, *, background):
        events.append(("provider", (engine, project_path, background)))

    monkeypatch.setattr(player_runtime, "create_project_world_controller", create_controller)
    monkeypatch.setattr(runtime_scene, "install_project_scene_provider", install_provider)
    if background:
        settings = tmp_path / "project_settings" / "project.json"
        settings.parent.mkdir()
        settings.write_text('{"background_scene_loading": true}', encoding="utf-8")
    runtime = _Runtime(tmp_path, "Main.scene", engine=_Engine())

    runtime._start_project_session()

    assert events == [
        ("modules", None),
        ("create", (runtime.project_path, "[PlayerRuntime]")),
        ("begin", controller),
        ("provider", (runtime._engine, runtime.project_path, background)),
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

    def reject_provider(engine, project_path, *, background):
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

    class Subscription:
        def close(self):
            events.append("unsubscribe")

    runtime._prefab_reloads = Subscription()
    runtime._pipeline_reload_binding = Subscription()

    with pytest.raises(RuntimeError, match="provider refused"):
        runtime._start_project_session()
    runtime.shutdown()

    assert events == ["begin", "provider", "end", "unsubscribe", "unsubscribe", "close modules"]
    assert not runtime._session_started
    assert runtime._engine is None


def test_diagnostics_wait_for_worker_while_player_keeps_ticking(monkeypatch):
    from types import SimpleNamespace

    import termin.engine
    from termin.engine import SceneLoadState

    events = []
    status = SimpleNamespace(state=SceneLoadState.LOADING)
    world = SimpleNamespace(scene_load_status=status)
    monkeypatch.setattr(termin.engine, "require_world_context", lambda scene, consumer: world)
    engine = SimpleNamespace(tick_and_render=lambda dt: events.append("tick"))
    runtime = PlayerRuntime(".", "Main.scene", engine=engine)
    runtime._background_scene_loading = True
    runtime._mcp_executor = SimpleNamespace(process_pending=lambda: events.append("diagnostics"))
    runtime._tick()
    assert events == ["tick"]
    status.state = SceneLoadState.READY
    runtime._tick()
    assert events == ["tick", "diagnostics", "tick"]

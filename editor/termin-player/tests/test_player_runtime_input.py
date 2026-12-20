"""Game input routing and transitions are also exercised by test_player_process_parity."""

from types import SimpleNamespace

from termin.player.runtime import PlayerRuntime


def test_player_runtime_camera_follows_published_viewport(monkeypatch):
    import termin.viewport

    runtime = PlayerRuntime(".", "Main.scene")
    assert runtime.camera is None
    assert runtime.scene is None
    assert runtime.scene_name == "Main.scene"
    assert runtime.delta_time == 0.0

    views = {(1, 10): SimpleNamespace(render_target=None),
             (1, 11): SimpleNamespace(render_target=SimpleNamespace(camera=object()))}
    monkeypatch.setattr(termin.viewport, "Viewport", SimpleNamespace(_from_handle=views.__getitem__))
    handle = (1, 10)
    runtime._bridge = SimpleNamespace(viewport_handle=lambda: handle)
    assert runtime.camera is None
    handle = (1, 11)
    assert runtime.camera is views[handle].render_target.camera


def test_player_runtime_shutdown_runs_after_failed_initialize():
    class _FailingRuntime(PlayerRuntime):
        def __init__(self):
            super().__init__(".", "scene.json")
            self.shutdown_called = False

        def initialize(self):
            return False

        def shutdown(self):
            self.shutdown_called = True

    runtime = _FailingRuntime()

    assert runtime.run() == 1
    assert runtime.exit_code == 1
    assert runtime.shutdown_called

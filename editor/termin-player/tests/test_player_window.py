import os
import sys
from types import SimpleNamespace

import pytest


def test_player_backend_window_receives_requested_mode_and_monitor():
    from termin.display.window import PresentationMode
    from termin.player.runtime import _create_player_backend_window

    calls = []

    class GraphicsSession:
        def create_window(self, title, width, height, *, presentation_mode, monitor_index, fullscreen):
            calls.append((title, width, height, presentation_mode, monitor_index, fullscreen))
            return object()

    _create_player_backend_window(
        GraphicsSession(),
        title="Game",
        width=1280,
        height=720,
        vsync=False,
        monitor_index=0,
        fullscreen=True,
    )

    assert calls == [("Game", 1280, 720, PresentationMode.IMMEDIATE, 0, True)]


def test_player_backend_window_reports_unsupported_requested_mode():
    from termin.player.runtime import _create_player_backend_window

    class GraphicsSession:
        def create_window(self, _title, _width, _height, *, presentation_mode, monitor_index, fullscreen):
            raise RuntimeError(f"unsupported {presentation_mode}")

    with pytest.raises(
        RuntimeError,
        match="requested presentation mode 'immediate'",
    ):
        _create_player_backend_window(
            GraphicsSession(),
            title="Game",
            width=1280,
            height=720,
            vsync=False,
        )


def test_monitor_selector_accepts_indices_and_unique_names():
    from termin.player.__main__ import _resolve_monitor

    names = ["Desk", "Side", "Side"]
    assert _resolve_monitor("Desk", names) == 0
    assert _resolve_monitor("2", names) == 2
    with pytest.raises(ValueError, match="Ambiguous"):
        _resolve_monitor("Side", names)
    for selector in ("3", "-1", "Missing"):
        with pytest.raises(ValueError, match="Unknown monitor"):
            _resolve_monitor(selector, names)


def test_play_applies_saved_monitor_and_honors_overrides(tmp_path, monkeypatch, capsys):
    import termin.player
    import termin.window
    from termin.player.__main__ import main
    from termin.player.monitor_preference import monitor_preference_path, write_monitor_preference

    monkeypatch.setenv("APPDATA" if os.name == "nt" else "XDG_CONFIG_HOME", str(tmp_path))
    path = monitor_preference_path()
    monitors = [SimpleNamespace(name="Side"), SimpleNamespace(name="Desk")]
    monkeypatch.setattr(termin.window, "list_monitors", lambda: monitors)
    window_monitors = []
    monkeypatch.setattr(
        termin.player, "run_project", lambda **kwargs: window_monitors.append(kwargs["monitor_index"]),
    )
    headless_calls = []

    def run_headless(**kwargs):
        headless_calls.append(kwargs)
        return SimpleNamespace(exit_code=0)

    monkeypatch.setattr(termin.player, "run_headless_project", run_headless)

    def play(*args):
        monkeypatch.setattr(sys, "argv", [
            "termin.player", str(tmp_path), "--scene", "main.scene", "--no-stdlib-sync", *args,
        ])
        main()

    play("--set-monitor", "0")
    monitors.reverse()
    play("--use-saved-monitor")
    play("--use-saved-monitor", "--monitor", "0")
    play()
    write_monitor_preference(path, "Disconnected")
    play("--use-saved-monitor")
    assert window_monitors == [1, 0, None, None]
    assert "Unknown monitor 'Disconnected'" in capsys.readouterr().err

    path.write_text('"1"', encoding="utf-8")
    play("--use-saved-monitor")
    assert window_monitors[-1] is None
    assert "Legacy monitor index 1" in capsys.readouterr().err

    play("--use-saved-monitor", "--headless", "--frames", "1")
    assert len(headless_calls) == 1
    assert capsys.readouterr().err == ""


@pytest.mark.parametrize("index, message", [
    ("0", "Multiple monitors"),
    ("2", "Unknown monitor"),
])
def test_unresolvable_index_keeps_previous_preference(tmp_path, monkeypatch, capsys, index, message):
    import termin.window
    from termin.player.__main__ import main
    from termin.player.monitor_preference import (
        monitor_preference_path, read_monitor_preference, write_monitor_preference,
    )

    monkeypatch.setenv("APPDATA" if os.name == "nt" else "XDG_CONFIG_HOME", str(tmp_path))
    path = monitor_preference_path()
    write_monitor_preference(path, "Desk")
    monitors = [SimpleNamespace(name="Side"), SimpleNamespace(name="Side")]
    monkeypatch.setattr(termin.window, "list_monitors", lambda: monitors)
    monkeypatch.setattr(sys, "argv", ["termin.player", "--set-monitor", index])
    with pytest.raises(SystemExit) as exc:
        main()
    assert exc.value.code == 2
    assert message in capsys.readouterr().err
    assert read_monitor_preference(path) == "Desk"


@pytest.mark.parametrize("quit_code", [0, 7])
def test_windowed_player_propagates_exit_code_to_cli(tmp_path, monkeypatch, quit_code):
    from termin.player import PlayerRuntime, request_quit
    from termin.player.__main__ import main

    def initialize(runtime):
        runtime.window = SimpleNamespace(
            should_close=lambda: False,
            set_should_close=lambda value: None,
        )
        return True

    def tick(runtime):
        assert request_quit(quit_code)

    monkeypatch.setattr(PlayerRuntime, "initialize", initialize)
    monkeypatch.setattr(PlayerRuntime, "_tick", tick)
    monkeypatch.setattr(PlayerRuntime, "shutdown", lambda runtime: None)
    monkeypatch.setattr(sys, "argv", [
        "termin.player", str(tmp_path), "--scene", "Main.scene", "--no-stdlib-sync",
    ])
    if quit_code:
        with pytest.raises(SystemExit) as exc:
            main()
        assert exc.value.code == quit_code
    else:
        assert main() is None


def test_windowed_player_startup_failure_reaches_cli(tmp_path, monkeypatch):
    from termin.player import PlayerRuntime
    from termin.player.__main__ import main

    monkeypatch.setattr(PlayerRuntime, "initialize", lambda runtime: False)
    monkeypatch.setattr(sys, "argv", [
        "termin.player", str(tmp_path), "--scene", "Main.scene", "--no-stdlib-sync",
    ])
    with pytest.raises(SystemExit) as exc:
        main()
    assert exc.value.code == 1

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

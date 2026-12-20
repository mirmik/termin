import pytest

from termin.window import (
    BackendWindow,
    MonitorInfo,
    WindowHandle,
    WindowManager,
    WindowedGraphicsSession,
    resolve_monitor,
)
from termin.graphics import GraphicsHost


def test_window_api_is_owned_by_termin_window():
    assert WindowHandle.__module__ == "termin.window._window_native"
    assert WindowManager.__module__ == "termin.window._window_native"
    assert WindowedGraphicsSession is not None
    assert BackendWindow is not None
    assert GraphicsHost is not None
    assert hasattr(WindowedGraphicsSession, "graphics")
    assert hasattr(WindowManager, "create_window")
    assert hasattr(WindowManager, "pump_events")
    assert hasattr(BackendWindow, "content_scale")
    assert hasattr(BackendWindow, "poll_events")


def test_monitor_policy_uses_desktop_coordinates_and_exclusive_edges():
    displays = [
        MonitorInfo("Desk", 0, 0, 1920, 1080),
        MonitorInfo("Side", -1080, -420, 1080, 1920),
        MonitorInfo("Side", 0, -900, 1600, 900),
    ]
    assert resolve_monitor("auto", displays) is None
    assert resolve_monitor("primary", displays) == 0
    assert resolve_monitor("Desk", displays) == 0
    assert resolve_monitor("2", displays) == 2
    assert resolve_monitor("cursor", displays, (-1080, -420)) == 1
    assert resolve_monitor("cursor", displays, (-1, 0)) == 1
    assert resolve_monitor("cursor", displays, (0, 0)) == 0
    assert resolve_monitor("cursor", displays, (0, -1)) == 2
    assert resolve_monitor("cursor", displays, (1600, -1)) is None
    assert resolve_monitor("cursor", displays) is None
    with pytest.raises(ValueError, match="Ambiguous"):
        resolve_monitor("Side", displays)
    for selector in ("3", "-1", "Missing", "9" * 40):
        with pytest.raises(ValueError, match="Unknown monitor"):
            resolve_monitor(selector, displays)


def test_monitor_can_have_a_reserved_name():
    displays = [MonitorInfo("auto", 0, 0, 640, 480), MonitorInfo("primary", 640, 0, 640, 480)]
    assert resolve_monitor("name:auto", displays) == 0
    assert resolve_monitor("name:primary", displays) == 1

"""Framework-neutral native window ownership."""

from termin_nanobind.runtime import preload_sdk_libs

preload_sdk_libs("termin_window")

from termin.window._window_native import (  # noqa: E402
    BackendWindow,
    BackendWindowSystem,
    MonitorInfo,
    PresentationMode,
    SDLBackendWindow,
    WindowHandle,
    WindowEventWake,
    WindowManager,
    WindowedGraphicsSession,
    list_monitors,
    resolve_monitor,
    quit_sdl,
)

__all__ = [
    "BackendWindow",
    "BackendWindowSystem",
    "MonitorInfo",
    "PresentationMode",
    "SDLBackendWindow",
    "WindowHandle",
    "WindowEventWake",
    "WindowManager",
    "WindowedGraphicsSession",
    "list_monitors",
    "resolve_monitor",
    "quit_sdl",
]

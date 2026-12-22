# termin-window

[Окно и показ изображения](../../../docs/render/windows.md) ·
[Устройство и команды GPU](../../../docs/render/devices.md)

`termin-window` is the lightweight installed SDK boundary for native windows
and platform presentation. `tgfx::GraphicsHost` in `termin-graphics` is the
only owner of the application `IRenderDevice`, `PipelineCache` and
`RenderContext2`; each `BackendWindow` owns only its native window and
per-window presentation resources. It depends on
`termin-base`, `termin-graphics`, and the selected platform window provider,
but not on scene, engine input, render, or materials packages.

Portable applications use `termin::create_native_windowed_graphics()` to get a
`WindowedGraphicsSession`. The session is a lifetime aggregate of the platform
`BackendWindowSystem` and the canonical `tgfx::GraphicsHost`, not another
graphics abstraction. Applications obtain renderer state from
`session->graphics()` and create any number of equal `BackendWindow`
presentation targets with `session->create_window()`. All GPU consumers and
windows must be destroyed before `session->close()`.

Python applications use the same ownership boundary directly:

```python
from termin.window import WindowManager, WindowedGraphicsSession
```

The `termin-window` distribution and its optional `_window_native` extension
are part of SDL-enabled `graphics` and `full` SDK profiles. Engine-level
`termin-display` is not required.
Each window reports the `GraphicsHost` identity that created it; this is an
identity/validation hook for injected composition and does not expose device
or context ownership through the window abstraction.
Windows consume `termin::WindowEvent`; the public application path covers
title, logical/framebuffer size, text input, event polling, semantic system
cursors, clipboard text, and presentation without exposing
SDL types.
Each window also reports its current per-window `content_scale` (physical
framebuffer pixels per logical coordinate). Resize events include the sampled
scale, and moving an SDL window to a display with another scale emits
`DisplayScaleChanged`; no process-global UI scale is stored.
SDL's process-global queue is routed through per-window pending queues, so
polling one `BackendWindow` does not consume events addressed to another and a
global quit request reaches every registered window.

`WindowManager.wait_events(timeout=None)` waits on the video/owner thread until
an event, a wake notification, or a relative timeout in seconds. It never
dispatches application callbacks: the first event returned by SDL's wait is
routed and retained for `pump_events()` / `take_events()` in C++. In Python a `GuiWindowAdapter`
drains its window's events through `consume_pending_events(manager, handle)`.
Already queued
portable events prevent sleeping. Native callers can use the same operation
on `WindowedGraphicsSession` before or without creating a manager.

Background producers retain `manager.wake_handle()` and call its `wake()` after
publishing work. The handle coalesces notifications and survives session
teardown (subsequent notifications are no-ops). The pending notification and
queued SDL event close the check-to-wait race; application code must not clear
notifications independently. Sending a rejected wake event logs and raises an
error. Python waits release the GIL. The caller must still drain all ready work
or report remaining backlog before waiting again.

Presentation readiness is separate from repaint demand. `BackendWindow.presentable`
is false for closed, minimized, hidden, or zero-size native windows. SDL exposes
restore/minimize/show/hide/expose as `PresentationChanged`. GUI window adapters
offer `render_ready` (dirty and presentable) and `set_repaint_wake(handle)`;
their dirty state survives unavailable presentation. Repaint invalidation during
composition schedules another frame instead of being cleared at frame end.

With native profiling enabled, `UI Present` includes the presentation output
transform and, on Vulkan, separate stages for the frame slot wait, image
acquire, composition command recording, queue submit and queue present. Each
stage reports elapsed wall time on the calling thread, including any driver
or compositor wait inside the measured call. The output transform includes its
submission. Use the parent section for the total and its children for attribution.

On Linux with SDL 2.0.22 or newer, a nonempty `WAYLAND_DISPLAY` makes native
Wayland the preferred video driver, followed by X11 if Wayland cannot
initialize. This avoids routing Wayland sessions through XWayland by SDL2's
default ordering; the XWayland Vulkan FIFO path can show frames out of order
on affected systems (see [the investigation](../../../docs/analysis/2026-09-18-vulkan-camera-jitter.md)).
An explicit `SDL_VIDEODRIVER`, an existing host video-driver hint, or an already
initialized SDL video subsystem takes precedence. Other platforms and X11-only
sessions retain SDL's normal driver selection. Startup logs report the actual
SDL video driver. `SDL_VIDEODRIVER=x11` remains available for explicit XWayland
diagnostics.

On Linux builds with `wayland-client`, the background reader also monitors
connection loss while SDL2 opens a presentation window. A known display
error rejects the window with `std::system_error`. If the connection breaks
inside `SDL_CreateWindow`, SDL2 can keep waiting for the initial configure
event forever. Once libwayland reports a permanent display error, the reader
allows one second for SDL to return. If the call is still stuck, the reader
writes a diagnostic to stderr and terminates the **entire client process**
with `_Exit(EXIT_FAILURE)`, bypassing cleanup. A slow compositor with a live
connection has no such deadline. This applies to both OpenGL and Vulkan.

The `termin_window_wayland_disconnect_before` and
`termin_window_wayland_disconnect_during` tests shut down only their own
client socket. The Wayland test executable leaves SIGTERM and SIGINT to the
test runner so that it can be stopped even during SDL initialization.

On native Wayland, a compositor can withhold frame callbacks indefinitely
when another window covers the surface. The next Vulkan FIFO present may
then block the event thread. Linux builds with the Wayland client development
files (`libwayland-dev` on Debian and Ubuntu) request a frame callback with
each VSync presentation. Until it arrives, `presentable()` returns false.
The callback wakes the SDL event wait. Direct rendering loops should keep
pumping events and wait via `WindowedGraphicsSession::wait_events` while
presentation is unavailable. The GUI adapter retains the pending repaint.

To reproduce the occlusion case without a project, run
`SDL_VIDEODRIVER=wayland TERMIN_TEST_MAX_SECONDS=5 task test:cpp -- --full`
under Weston with lavapipe. When `termin_window_backend_triangle_vulkan_vsync`
starts rendering, cover the whole output with `weston-fullscreen` for the
rest of the test. The triangle must still exit on its five-second deadline.
Repeat with a shorter cover and check that frames resume after uncovering.
In an editor session, check that Play, Stop and MCP calls remain responsive
with the window covered, minimized and restored.

The framework-neutral `WindowManager` owns a collection of
`BackendWindow` objects created on one borrowed `WindowedGraphicsSession`. It
publishes stable generational handles, ordered per-window event batches and
deterministic close order. Application code owns the mapping from those
handles to UI-framework or raw-rendering content, render scheduling,
main/secondary roles and exit policy. See
[Framework-Neutral Window Management](../../../docs/architecture/2026-07-23-framework-neutral-window-management.md).

The concrete `termin::SDLBackendWindow` remains available as an escape hatch
for integrations that need an SDL native handle. Applications link through:

```cmake
find_package(termin_window CONFIG REQUIRED)
target_link_libraries(app PRIVATE termin_window::termin_window)
```

Engine input routing remains in `termin-display` and is attached through its
neutral window input bridge. `termin_gui_native::window_adapter` translates
portable pointer, wheel, keyboard, text, and HiDPI coordinates into native GUI
document events and borrows one manager-owned window for platform services and
presentation. It never owns or closes that window. Applications retain window,
graphics-session, loop, and exit-policy ownership. `termin-window` does not
depend on either UI target.

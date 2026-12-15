#pragma once

#include <cstdint>
#include <memory>

struct SDL_Window;
struct wl_callback;
struct wl_surface;

namespace termin {
    class WindowEventWake;

    // Owned and dispatched on the SDL event thread. No separate display
    // connection or event loop is needed for the SDL-owned surface.
    class WaylandFrameCallback {
    public:
        WaylandFrameCallback() = default;
        WaylandFrameCallback(const WaylandFrameCallback&) = delete;
        WaylandFrameCallback& operator=(const WaylandFrameCallback&) = delete;
        ~WaylandFrameCallback();

        void attach(SDL_Window* window, std::shared_ptr<WindowEventWake> wake);
        bool pending() const { return callback_ != nullptr; }
        void request();
        void cancel() noexcept;

    private:
        static void done(void* data, wl_callback* callback, uint32_t time) noexcept;
        wl_surface* surface_ = nullptr;
        wl_callback* callback_ = nullptr;
        std::shared_ptr<WindowEventWake> wake_;
    };
} // namespace termin

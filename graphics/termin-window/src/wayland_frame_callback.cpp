#include "wayland_frame_callback.hpp"

#include <cstring>
#include <stdexcept>
#include <utility>

#include <termin/platform/backend_window.hpp>
#include <tcbase/tc_log.h>
#include <SDL2/SDL_syswm.h>
#include <wayland-client.h>

namespace termin {
    WaylandFrameCallback::~WaylandFrameCallback() {
        cancel();
    }

    void WaylandFrameCallback::attach(SDL_Window* window, std::shared_ptr<WindowEventWake> wake) {
#ifdef SDL_VIDEO_DRIVER_WAYLAND
        if (std::strcmp(SDL_GetCurrentVideoDriver(), "wayland") != 0)
            return;
        SDL_SysWMinfo info{};
        SDL_VERSION(&info.version);
        if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WAYLAND || !info.info.wl.surface) {
            tc_log_error("[SDLBackendWindow] Wayland surface unavailable: %s", SDL_GetError());
            throw std::runtime_error("Cannot request Wayland frame callbacks without a surface");
        }
        surface_ = info.info.wl.surface;
        wake_ = std::move(wake);
#else
        (void)window;
        (void)wake;
#endif
    }

    void WaylandFrameCallback::request() {
        if (!surface_)
            return;
        // The next Vulkan present commits this callback with the buffer.
        // A compositor may withhold it indefinitely while the window is covered.
        static constexpr wl_callback_listener listener{done};
        callback_ = wl_surface_frame(surface_);
        if (!callback_ || wl_callback_add_listener(callback_, &listener, this) != 0) {
            cancel();
            tc_log_error("[SDLBackendWindow] Wayland frame callback registration failed");
            throw std::runtime_error("Cannot register Wayland frame callback");
        }
    }

    void WaylandFrameCallback::cancel() noexcept {
        if (callback_)
            wl_callback_destroy(std::exchange(callback_, nullptr));
    }

    void WaylandFrameCallback::done(void* data, wl_callback*, uint32_t) noexcept {
        auto& self = *static_cast<WaylandFrameCallback*>(data);
        self.cancel();
        try {
            self.wake_->wake();
        } catch (const std::exception& error) {
            tc_log_error("[SDLBackendWindow] Wayland frame wake failed: %s", error.what());
        }
    }
} // namespace termin

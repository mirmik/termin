#include "termin/platform/backend_window.hpp"

#include <chrono>
#include <stdexcept>
#include <thread>

#include "tgfx2/graphics_host.hpp"

extern "C" {
#include <tcbase/tc_log.h>
}

#ifdef TERMIN_WINDOW_HAS_SDL
#include "termin/platform/sdl_backend_window.hpp"
#endif

namespace termin {

    void BackendWindowSystem::wait_events(std::optional<double>) {
        tc_log_error("[BackendWindowSystem] event waiting is not implemented by this host");
        throw std::logic_error("BackendWindowSystem does not support event waiting");
    }

    std::shared_ptr<WindowEventWake> BackendWindowSystem::wake_handle() {
        tc_log_error("[BackendWindowSystem] event wake is not implemented by this host");
        throw std::logic_error("BackendWindowSystem does not support event wake");
    }

    void BackendWindow::wait_for_events(double timeout) {
        std::this_thread::sleep_for(std::chrono::duration<double>(timeout));
    }

    void BackendWindow::poll_events() {
        poll_events_until_shortcut(std::nullopt);
    }

    bool BackendWindow::poll_events_until_shortcut(std::optional<int32_t> key, uint32_t modifiers) {
        WindowEvent event;
        while (poll_event(event)) {
            if (key && event.type == WindowEventType::KeyPressed && !event.key.repeat &&
                window_key_code(event.key.key) == *key && event.key.modifiers == modifiers) {
                return true;
            }
            if (event_handler_) {
                event_handler_(event);
            }
        }
        return false;
    }

    void BackendWindow::set_event_handler(std::function<void(const WindowEvent&)> handler) {
        event_handler_ = std::move(handler);
    }

    WindowedGraphicsSession::WindowedGraphicsSession(BackendWindowSystemPtr windows,
                                                     std::unique_ptr<tgfx::GraphicsHost> graphics)
        : windows_(std::move(windows)),
          graphics_(std::move(graphics)) {
        if (!windows_ || !graphics_) {
            throw std::invalid_argument("WindowedGraphicsSession requires a window system and GraphicsHost");
        }
    }

    WindowedGraphicsSession::~WindowedGraphicsSession() {
        if (closed_)
            return;
        if (active_window_managers_ != 0) {
            tc_log_error("[WindowedGraphicsSession] destroyed with %zu live WindowManager instance(s)",
                         active_window_managers_);
            return;
        }
        if (windows_ && windows_->live_window_count() != 0) {
            tc_log_error("[WindowedGraphicsSession] destroyed with %zu live presentation window(s)",
                         windows_->live_window_count());
            return;
        }
        try {
            close();
        } catch (const std::exception& error) {
            tc_log_error("[WindowedGraphicsSession] shutdown failed: %s", error.what());
        }
    }

    tgfx::GraphicsHost& WindowedGraphicsSession::graphics() {
        if (!graphics_ || graphics_->is_closed()) {
            throw std::logic_error("WindowedGraphicsSession: graphics host is closed");
        }
        return *graphics_;
    }

    const tgfx::GraphicsHost& WindowedGraphicsSession::graphics() const {
        if (!graphics_ || graphics_->is_closed()) {
            throw std::logic_error("WindowedGraphicsSession: graphics host is closed");
        }
        return *graphics_;
    }

    BackendWindowPtr WindowedGraphicsSession::create_window(const WindowConfig& config) {
        if (closed_) {
            throw std::logic_error("WindowedGraphicsSession::create_window called after close");
        }
        return windows_->create_window(graphics(), config);
    }

    void WindowedGraphicsSession::attach_window_manager() {
        if (closed_) {
            tc_log_error("[WindowedGraphicsSession] cannot attach WindowManager after close");
            throw std::logic_error("WindowedGraphicsSession cannot attach WindowManager after close");
        }
        if (active_window_managers_ != 0) {
            tc_log_error("[WindowedGraphicsSession] only one WindowManager may own the window collection");
            throw std::logic_error("WindowedGraphicsSession already has an active WindowManager");
        }
        ++active_window_managers_;
    }

    void WindowedGraphicsSession::wait_events(std::optional<double> timeout) {
        if (closed_)
            throw std::logic_error("WindowedGraphicsSession::wait_events called after close");
        windows_->wait_events(timeout);
    }

    std::shared_ptr<WindowEventWake> WindowedGraphicsSession::wake_handle() {
        if (closed_)
            throw std::logic_error("WindowedGraphicsSession::wake_handle called after close");
        return windows_->wake_handle();
    }

    void WindowedGraphicsSession::detach_window_manager() noexcept {
        if (active_window_managers_ == 0) {
            tc_log_error("[WindowedGraphicsSession] WindowManager attachment count underflow");
            return;
        }
        --active_window_managers_;
    }

    void WindowedGraphicsSession::close() {
        if (closed_)
            return;
        if (active_window_managers_ != 0) {
            tc_log_error("[WindowedGraphicsSession] close requires WindowManager to close first");
            throw std::logic_error("WindowedGraphicsSession::close requires WindowManager to close first");
        }
        if (windows_->live_window_count() != 0) {
            throw std::logic_error("WindowedGraphicsSession::close requires all presentation windows to be closed");
        }
        windows_->close(*graphics_);
        closed_ = true;
    }

    BackendWindowSystemPtr create_native_window_system() {
#ifdef TERMIN_WINDOW_HAS_SDL
        return std::make_unique<SDLWindowSystem>();
#else
        throw std::runtime_error("create_native_window_system: this termin-window build has no native backend");
#endif
    }

    std::unique_ptr<WindowedGraphicsSession> create_native_windowed_graphics() {
        BackendWindowSystemPtr windows = create_native_window_system();
        std::unique_ptr<tgfx::GraphicsHost> graphics = windows->create_graphics_host();
        return std::make_unique<WindowedGraphicsSession>(std::move(windows), std::move(graphics));
    }

} // namespace termin

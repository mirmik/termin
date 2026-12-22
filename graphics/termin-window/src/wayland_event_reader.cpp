#include "wayland_event_reader.hpp"

#include <SDL2/SDL_syswm.h>
#include <wayland-client-core.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <system_error>

#include <tcbase/tc_log.h>

namespace termin {

std::unique_ptr<WaylandEventReader> WaylandEventReader::start(SDL_Window* bootstrap) {
#ifdef SDL_VIDEO_DRIVER_WAYLAND
    if (std::strcmp(SDL_GetCurrentVideoDriver(), "wayland") != 0)
        return nullptr;

    try {
        SDL_SysWMinfo info{};
        SDL_VERSION(&info.version);
        if (!SDL_GetWindowWMInfo(bootstrap, &info))
            throw std::runtime_error(SDL_GetError());
        if (info.subsystem != SDL_SYSWM_WAYLAND || !info.info.wl.display)
            throw std::runtime_error("SDL did not provide the Wayland display");

        auto* display = info.info.wl.display;
        auto reader = std::unique_ptr<WaylandEventReader>(new WaylandEventReader(display));
        reader->queue_ = wl_display_create_queue(display);
        if (!reader->queue_)
            throw std::runtime_error("wl_display_create_queue failed");
        reader->stop_fd_ = eventfd(0, EFD_CLOEXEC);
        if (reader->stop_fd_ < 0)
            throw std::system_error(errno, std::generic_category(), "eventfd");
        reader->thread_ = std::thread(&WaylandEventReader::run, reader.get());
        return reader;
    } catch (const std::exception& e) {
        tc_log_error("[WaylandEventReader] startup failed: %s", e.what());
        throw;
    }
#else
    (void)bootstrap;
    return nullptr;
#endif
}

WaylandEventReader::~WaylandEventReader() {
    if (thread_.joinable()) {
        while (eventfd_write(stop_fd_, 1) < 0) {
            if (errno != EINTR) {
                tc_log_error("[WaylandEventReader] cannot signal shutdown: %s", std::strerror(errno));
                std::terminate();
            }
        }
        thread_.join();
    }
    if (stop_fd_ >= 0)
        close(stop_fd_);
    if (queue_)
        wl_event_queue_destroy(queue_);
}

static void report_disconnect(int error) {
    tc_log_error("[WaylandEventReader] cannot create window: %s", std::strerror(error));
    throw std::system_error(error, std::generic_category(), "Wayland display disconnected");
}

void WaylandEventReader::check_connection() const {
    if (const int error = wl_display_get_error(display_))
        report_disconnect(error);
}

std::unique_lock<std::timed_mutex> WaylandEventReader::guard_window_creation() {
    std::unique_lock lock(creating_window_);
    // Check under the lock so the reader cannot miss a concurrent disconnect.
    if (const int error = wl_display_get_error(display_)) {
        lock.unlock();
        report_disconnect(error);
    }
    return lock;
}

void WaylandEventReader::run() noexcept {
    auto* display = display_;
    pollfd fds[] = {{wl_display_get_fd(display), POLLIN, 0}, {stop_fd_, POLLIN, 0}};
    for (;;) {
        // No proxy targets this queue. It stays empty even when SDL's default
        // queue has pending input. libwayland routes reads to the original
        // queues, leaving dispatch exclusively to their owners (SDL, WSI).
        if (wl_display_prepare_read_queue(display, queue_) < 0) {
            tc_log_error("[WaylandEventReader] prepare failed: %s", std::strerror(errno));
            break;
        }
        const int ready = poll(fds, 2, -1);
        if (ready < 0 || fds[1].revents) {
            const int error = errno;
            wl_display_cancel_read(display);
            if (ready < 0) {
                if (error == EINTR)
                    continue;
                tc_log_error("[WaylandEventReader] poll failed: %s", std::strerror(error));
            }
            return;
        }
        // Also let libwayland record a hangup/error for other readers.
        if (wl_display_read_events(display) < 0) {
            tc_log_error("[WaylandEventReader] read failed: %s", std::strerror(errno));
            break;
        }
    }

    // SDL2's Wayland_ShowWindow loops until the initial configure, ignoring
    // dispatch errors. Only a permanent display error makes that impossible.
    // Give SDL a chance to unwind. Never time out a healthy compositor.
    if (wl_display_get_error(display) != 0) {
        std::unique_lock lock(creating_window_, std::defer_lock);
        if (!lock.try_lock_for(std::chrono::seconds(1))) {
            // SDL owns the video thread. Unwinding it or running teardown on
            // this thread would be unsafe. Avoid callbacks into the host here.
            constexpr char message[] =
                "[WaylandEventReader] display lost inside SDL_CreateWindow; terminating stuck client\n";
            while (write(STDERR_FILENO, message, sizeof(message) - 1) < 0 && errno == EINTR) {
            }
            std::_Exit(EXIT_FAILURE);
        }
    }
}

} // namespace termin

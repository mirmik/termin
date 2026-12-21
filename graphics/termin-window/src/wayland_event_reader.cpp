#include "wayland_event_reader.hpp"

#include <SDL2/SDL_syswm.h>
#include <wayland-client-core.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cerrno>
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

        auto reader = std::unique_ptr<WaylandEventReader>(new WaylandEventReader);
        auto* display = info.info.wl.display;
        reader->queue_ = wl_display_create_queue(display);
        if (!reader->queue_)
            throw std::runtime_error("wl_display_create_queue failed");
        reader->stop_fd_ = eventfd(0, EFD_CLOEXEC);
        if (reader->stop_fd_ < 0)
            throw std::system_error(errno, std::generic_category(), "eventfd");
        reader->thread_ = std::thread(&WaylandEventReader::run, reader.get(), display);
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

void WaylandEventReader::run(wl_display* display) const noexcept {
    pollfd fds[] = {{wl_display_get_fd(display), POLLIN, 0}, {stop_fd_, POLLIN, 0}};
    for (;;) {
        // No proxy targets this queue. It stays empty even when SDL's default
        // queue has pending input. libwayland routes reads to the original
        // queues, leaving dispatch exclusively to their owners (SDL, WSI).
        if (wl_display_prepare_read_queue(display, queue_) < 0) {
            tc_log_error("[WaylandEventReader] prepare failed: %s", std::strerror(errno));
            return;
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
            return;
        }
    }
}

} // namespace termin

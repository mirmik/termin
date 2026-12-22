#include "termin/platform/sdl_backend_window.hpp"
#include "tgfx2/graphics_host.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>

#include <SDL2/SDL_syswm.h>
#include <sys/socket.h>
#include <wayland-client.h>

#ifdef SDL_VIDEO_DRIVER_WAYLAND
namespace {

using namespace std::chrono_literals;

void done(void* data, wl_callback*, uint32_t) {
    static_cast<std::atomic_bool*>(data)->store(true);
}

constexpr wl_callback_listener listener{done};

void disconnect(wl_display* display) {
    // Shut down only this test client's connection, never the compositor.
    if (shutdown(wl_display_get_fd(display), SHUT_RDWR) != 0) {
        std::perror("Wayland test shutdown");
        std::_Exit(2);
    }
}

constexpr wl_callback_listener disconnect_listener{
    [](void* data, wl_callback*, uint32_t) { disconnect(static_cast<wl_display*>(data)); }};

void check_disconnect(termin::WindowedGraphicsSession& session, wl_display* display, bool during) {
    std::unique_ptr<wl_callback, decltype(&wl_callback_destroy)> pending(nullptr, wl_callback_destroy);
    if (during) {
        // The background reader never dispatches the default queue. Leave
        // the disconnect callback pending for SDL_CreateWindow to dispatch.
        pending.reset(wl_display_sync(display));
        if (!pending || wl_callback_add_listener(pending.get(), &disconnect_listener, display) < 0)
            throw std::runtime_error("cannot set up disconnect callback");
        std::unique_ptr<wl_event_queue, decltype(&wl_event_queue_destroy)> queue(
            wl_display_create_queue(display), wl_event_queue_destroy);
        if (!queue || wl_display_roundtrip_queue(display, queue.get()) < 0)
            throw std::runtime_error("cannot queue disconnect before opening the window");
    } else {
        disconnect(display);
        if (wl_display_roundtrip(display) >= 0 || !wl_display_get_error(display))
            throw std::runtime_error("expected a disconnected Wayland display");
    }
    try {
        session.create_window({"Disconnected", 320, 200});
    } catch (const std::system_error& error) {
        if (!wl_display_get_error(display) || error.code().value() != wl_display_get_error(display))
            throw;
        return;
    }
    throw std::runtime_error("created a window on a disconnected display");
}

void check_reader(wl_display* display) {
    std::atomic_bool dispatched{false};
    std::unique_ptr<wl_callback, decltype(&wl_callback_destroy)> pending(
        wl_display_sync(display), wl_callback_destroy);
    if (!pending || wl_callback_add_listener(pending.get(), &listener, &dispatched) < 0)
        throw std::runtime_error("cannot set up default queue callback");

    std::unique_ptr<wl_event_queue, decltype(&wl_event_queue_destroy)> queue(
        wl_display_create_queue(display), wl_event_queue_destroy);
    if (!queue)
        throw std::runtime_error("cannot create probe queue");
    // Assign the queue at proxy creation, before another thread can read
    // the reply. Never change SDL's display proxy itself.
    std::unique_ptr<wl_display, decltype(&wl_proxy_wrapper_destroy)> wrapper(
        static_cast<wl_display*>(wl_proxy_create_wrapper(display)), wl_proxy_wrapper_destroy);
    if (!wrapper)
        throw std::runtime_error("cannot wrap display");
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(wrapper.get()), queue.get());

    // The second response requires a fresh read while the default queue
    // already has pending work. dispatch_queue_pending never reads the fd.
    for (int i = 0; i < 2; ++i) {
        std::atomic_bool received{false};
        std::unique_ptr<wl_callback, decltype(&wl_callback_destroy)> probe(
            wl_display_sync(wrapper.get()), wl_callback_destroy);
        if (!probe)
            throw std::runtime_error("cannot create sync probe");
        if (wl_callback_add_listener(probe.get(), &listener, &received) < 0 ||
            wl_display_flush(display) < 0)
            throw std::runtime_error("cannot send sync probe");
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        while (!received && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(5ms);
            if (wl_display_dispatch_queue_pending(display, queue.get()) < 0)
                throw std::runtime_error("probe dispatch failed");
        }
        if (!received || dispatched)
            throw std::runtime_error("background read stalled or dispatched the default queue");
    }
    SDL_PumpEvents();
    if (!dispatched)
        throw std::runtime_error("SDL did not dispatch the queued callback");
}

} // namespace
#endif

int main(int argc, char** argv) {
#ifdef SDL_VIDEO_DRIVER_WAYLAND
    if (!std::getenv("WAYLAND_DISPLAY"))
        return 77;
    try {
        // This probe has no application loop to consume SDL_QUIT on SIGTERM.
        if (!SDL_SetHintWithPriority(SDL_HINT_NO_SIGNAL_HANDLERS, "1", SDL_HINT_OVERRIDE))
            throw std::runtime_error("cannot preserve test runner signal handling");
        const std::string_view mode = argc > 1 ? argv[1] : "";
        if (argc > 2 || (argc == 2 && mode != "--disconnect-during" && mode != "--disconnect-before"))
            throw std::runtime_error("unknown Wayland test mode");
        auto session = termin::create_native_windowed_graphics();
        auto first = session->create_window({"Wayland first", 320, 200});
        auto second = session->create_window({"Wayland second", 320, 200});
        first.reset();
        SDL_SysWMinfo info{};
        SDL_VERSION(&info.version);
        auto* window = static_cast<termin::SDLBackendWindow&>(*second).sdl_window();
        if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WAYLAND)
            throw std::runtime_error("missing Wayland display");
        if (argc == 1) {
            check_reader(info.info.wl.display);
            session->wait_events(0.01);
        } else {
            check_disconnect(*session, info.info.wl.display, mode == "--disconnect-during");
        }
        second.reset();
        session->close();
        if (argc == 2)
            std::fprintf(stderr, "Window creation rejected after disconnect\n");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Wayland reader test failed: %s\n", error.what());
        return 1;
    }
#else
    return 77;
#endif
}

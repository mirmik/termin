#include "termin/platform/sdl_backend_window.hpp"
#include "tgfx2/graphics_host.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <thread>

#include <SDL2/SDL_syswm.h>
#include <wayland-client.h>

#ifdef SDL_VIDEO_DRIVER_WAYLAND
namespace {

using namespace std::chrono_literals;

void done(void* data, wl_callback*, uint32_t) {
    static_cast<std::atomic_bool*>(data)->store(true);
}

constexpr wl_callback_listener listener{done};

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

int main() {
#ifdef SDL_VIDEO_DRIVER_WAYLAND
    if (!std::getenv("WAYLAND_DISPLAY"))
        return 77;
    try {
        auto session = termin::create_native_windowed_graphics();
        auto first = session->create_window({"Wayland first", 320, 200});
        auto second = session->create_window({"Wayland second", 320, 200});
        first.reset();
        SDL_SysWMinfo info{};
        SDL_VERSION(&info.version);
        auto* window = static_cast<termin::SDLBackendWindow&>(*second).sdl_window();
        if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WAYLAND)
            throw std::runtime_error("missing Wayland display");
        check_reader(info.info.wl.display);
        session->wait_events(0.01);
        second.reset();
        session->close();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Wayland reader test failed: %s\n", error.what());
        return 1;
    }
#else
    return 77;
#endif
}

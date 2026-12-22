#pragma once

#include <memory>
#include <mutex>
#include <thread>

struct SDL_Window;
struct wl_display;
struct wl_event_queue;

namespace termin {

// SDL owns the display for the video subsystem's lifetime, even after the
// temporary Vulkan bootstrap window used to discover it has been destroyed.
class WaylandEventReader final {
public:
    static std::unique_ptr<WaylandEventReader> start(SDL_Window* bootstrap);
    ~WaylandEventReader();

    // Held only across the synchronous SDL_CreateWindow call on the video thread.
    [[nodiscard]] std::unique_lock<std::timed_mutex> guard_window_creation();
    void check_connection() const;

private:
    explicit WaylandEventReader(wl_display* display) : display_(display) {}
    void run() noexcept;

    wl_display* display_;
    std::timed_mutex creating_window_;
    wl_event_queue* queue_ = nullptr;
    int stop_fd_ = -1;
    std::thread thread_;
};

} // namespace termin

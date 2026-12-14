#pragma once

#include <memory>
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

private:
    WaylandEventReader() = default;
    void run(wl_display* display) const noexcept;

    wl_event_queue* queue_ = nullptr;
    int stop_fd_ = -1;
    std::thread thread_;
};

} // namespace termin

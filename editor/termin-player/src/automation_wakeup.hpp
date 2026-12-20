#pragma once

#include <atomic>
#include <termin/engine/world_controller.hpp>

namespace termin::player {

    // Producers only signal. The frame thread consumes the notification
    // before draining, so a concurrent enqueue can rearm the next poll.
    class AutomationWakeup {
        std::atomic<bool> pending{false};

    public:
        void notify() { pending.store(true); }

        template <class LoadState>
        bool take_if_ready(LoadState load_state) {
            return pending.load() && load_state() != SceneLoadState::Loading && pending.exchange(false);
        }
    };

} // namespace termin::player

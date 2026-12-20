#pragma once

#include <tcbase/tc_resource_load.h>
#include <thread>

namespace tc {
    // Stack-owned, synchronous observer of demand reads on the calling thread.
    // The ticket is borrowed only for the callback. Use on_complete for delivery.
    class TCBASE_API ResourceLoadScope {
    public:
        using Observer = void (*)(tc_resource_load_ticket*, void*) noexcept;
        ResourceLoadScope(Observer observer, void* user);
        ~ResourceLoadScope();
        ResourceLoadScope(const ResourceLoadScope&) = delete;
        ResourceLoadScope& operator=(const ResourceLoadScope&) = delete;

    private:
        friend auto ::tc_resource_load_enqueue_observed(tc_resource_store*, tc_handle) -> tc_resource_load_result;
        std::thread::id thread_;
        Observer observer_;
        void* user_;
        ResourceLoadScope* next_;
    };
}

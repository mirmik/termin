#include <tcbase/resource_load_scope.hpp>
#include <mutex>

namespace {
    std::mutex scopes_mutex;
    tc::ResourceLoadScope* scopes = nullptr;
}

tc::ResourceLoadScope::ResourceLoadScope(Observer observer, void* user)
    : thread_(std::this_thread::get_id()), observer_(observer), user_(user) {
    std::lock_guard lock(scopes_mutex);
    next_ = scopes;
    scopes = this;
}

tc::ResourceLoadScope::~ResourceLoadScope() {
    std::lock_guard lock(scopes_mutex);
    auto** link = &scopes;
    while (*link != this)
        link = &(*link)->next_;
    *link = next_;
}

tc_resource_load_result tc_resource_load_enqueue_observed(tc_resource_store* store, tc_handle handle) {
    tc_resource_load_ticket* ticket = nullptr;
    const auto result = tc_resource_load_enqueue(store, handle, &ticket);
    if (!ticket)
        return result;

    // Only the owning thread can exit its scope. The observer may reenter
    // resource loading or receive an already completed ticket inline.
    tc::ResourceLoadScope* scope;
    {
        std::lock_guard lock(scopes_mutex);
        scope = scopes;
        while (scope && scope->thread_ != std::this_thread::get_id())
            scope = scope->next_;
    }
    if (scope && scope->observer_)
        scope->observer_(ticket, scope->user_);
    tc_resource_load_release(ticket);
    return result;
}

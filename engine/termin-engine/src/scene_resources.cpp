#include "scene_resource_fields.hpp"

#include <atomic>
#include <termin/entity/component.hpp>
#include <unordered_map>

namespace {
    using namespace termin;

    struct Hash {
        size_t operator()(tc_graphics_resource key) const {
            return (size_t(key.handle.generation) * 31 + key.handle.index) * 31 + key.kind;
        }
    };
    struct Equal {
        bool operator()(tc_graphics_resource a, tc_graphics_resource b) const {
            return a.kind == b.kind && tc_handle_eq(a.handle, b.handle);
        }
    };

    std::atomic<detail::PythonResourceCollector> python_collector{nullptr};

    bool collect(tc_component* component, tc_resource_set* set, bool inspect_only) {
        const char* type = tc_component_type_name(component);
        try {
            if (!inspect_only) {
                for (auto name = type; name; name = tc_runtime_type_registry_get_parent(name)) {
                    auto* binding = static_cast<tc_component_resource_binding*>(
                        tc_runtime_type_registry_get_binding(name, TC_COMPONENT_RESOURCE_BINDING));
                    if (binding)
                        return binding->collect && binding->collect(component, set);
                }
            }
            if (component->kind == TC_PYTHON_COMPONENT) {
                auto bridge = python_collector.load();
                return bridge && bridge(component, set, inspect_only);
            }
            return detail::visit_resource_fields(
                type,
                CxxComponent::from_tc(component),
                tc::TypeBackend::Cpp,
                [set](const auto& adapter, bool list, const auto& value) {
                    return adapter.visit(
                        value,
                        list,
                        [](tc_graphics_resource ref, void* destination) {
                            return tc_handle_is_invalid(ref.handle) ||
                                   tc_resource_set_add(static_cast<tc_resource_set*>(destination), ref);
                        },
                        set);
                });
        } catch (const std::exception& e) {
            tc_log(TC_LOG_ERROR, "[resources] %s: %s", type, e.what());
        } catch (...) {
            tc_log(TC_LOG_ERROR, "[resources] Exception collecting %s", type);
        }
        return false;
    }
} // namespace

void termin::detail::install_python_resource_collector(PythonResourceCollector collector) {
    python_collector.store(collector);
}

struct tc_resource_set {
    std::vector<tc_graphics_resource> entries;
    std::unordered_map<tc_graphics_resource, size_t, Hash, Equal> positions;

    ~tc_resource_set() {
        for (auto ref : entries)
            termin::graphics_resource_adapter(ref.kind)->release(ref.handle);
    }
};

std::span<const tc_graphics_resource> termin::ResourceSet::entries() const& {
    return set_->entries;
}

tc_resource_set* tc_resource_set_new() {
    return new (std::nothrow) tc_resource_set;
}

void tc_resource_set_free(tc_resource_set* set) {
    delete set;
}

size_t tc_resource_set_size(const tc_resource_set* set) {
    return set ? set->entries.size() : 0;
}

bool tc_resource_set_at(const tc_resource_set* set, size_t index, tc_graphics_resource* out) {
    if (!set || !out || index >= set->entries.size())
        return false;
    *out = set->entries[index];
    return true;
}

bool tc_resource_set_contains(const tc_resource_set* set, tc_graphics_resource ref) {
    return set && set->positions.count(ref);
}

bool tc_resource_set_add(tc_resource_set* set, tc_graphics_resource ref) {
    auto* adapter = termin::graphics_resource_adapter(ref.kind);
    if (!set || !adapter || tc_handle_is_invalid(ref.handle))
        return false;
    if (tc_resource_set_contains(set, ref))
        return true;
    if (!adapter->acquire(ref.handle))
        return false;
    try {
        set->entries.push_back(ref);
        set->positions.emplace(ref, set->entries.size() - 1);
        return true;
    } catch (...) {
        if (set->entries.size() > set->positions.size())
            set->entries.pop_back();
        adapter->release(ref.handle);
        tc_log(TC_LOG_ERROR, "[resources] Cannot grow resource set");
        return false;
    }
}

bool tc_resource_set_remove(tc_resource_set* set, tc_graphics_resource ref) {
    if (!set)
        return false;
    auto it = set->positions.find(ref);
    if (it == set->positions.end())
        return false;
    auto last = set->entries.back();
    set->entries[it->second] = last;
    set->positions.at(last) = it->second;
    set->entries.pop_back();
    set->positions.erase(it);
    return termin::graphics_resource_adapter(ref.kind)->release(ref.handle);
}

bool tc_component_collect_inspect_resources(tc_component* component, tc_resource_set* destination) {
    return component && destination && collect(component, destination, true);
}

tc_resource_set* tc_scene_collect_resources(tc_scene_handle scene) {
    auto* pool = tc_scene_entity_pool(scene);
    if (!pool) {
        tc_log(TC_LOG_ERROR, "[resources] Scene has no live entity pool");
        return nullptr;
    }
    struct Walk {
        tc_resource_set* set;
        bool ok;
    } walk{tc_resource_set_new(), true};
    if (!walk.set)
        return nullptr;
    tc_entity_pool_foreach(
        pool,
        [](tc_entity_pool* pool, tc_entity_id id, void* user) {
            auto& walk = *static_cast<Walk*>(user);
            size_t count = tc_entity_pool_component_count(pool, id);
            for (size_t i = 0; i < count; ++i) {
                auto* component = tc_entity_pool_component_at(pool, id, i);
                if (component && !collect(component, walk.set, false)) {
                    tc_log(TC_LOG_ERROR,
                           "[resources] Collection failed for %s on entity %u",
                           tc_component_type_name(component),
                           id.index);
                    walk.ok = false;
                    return false;
                }
            }
            return true;
        },
        &walk);
    if (!walk.ok) {
        tc_resource_set_free(walk.set);
        return nullptr;
    }
    return walk.set;
}

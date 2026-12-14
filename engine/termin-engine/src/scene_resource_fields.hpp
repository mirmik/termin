#pragma once

#include <tc_inspect_cpp.hpp>
#include <termin/engine/scene_resources.hpp>

namespace termin::detail {

    using PythonResourceCollector = bool (*)(tc_component*, tc_resource_set*, bool inspect_only);
    TERMIN_ENGINE_API void install_python_resource_collector(PythonResourceCollector collector);

    // Keep only the most-derived declaration of each path, including when
    // a non-resource field hides a resource field. Never read unrelated fields.
    template <class Visit>
    bool visit_resource_fields(const char* type, void* object, tc::TypeBackend backend, Visit visit) {
        auto& registry = tc::InspectRegistry::instance();
        const std::string concrete(type);
        for (auto current = type; current; current = tc_runtime_type_registry_get_parent(current)) {
            for (const auto& field : registry.fields(current)) {
                auto* adapter = graphics_field_adapter(field.kind);
                if (!adapter || registry.find_field(concrete, field.path) != &field)
                    continue;
                if (!object || !field.raw_getter || registry.get_type_backend(current) != backend ||
                    !visit(*adapter, field.kind == adapter->list, field.raw_getter(object))) {
                    tc_log(TC_LOG_ERROR,
                           "[resources] Cannot read %s.%s (%s)",
                           type,
                           field.path.c_str(),
                           field.kind.c_str());
                    return false;
                }
            }
        }
        return true;
    }

} // namespace termin::detail

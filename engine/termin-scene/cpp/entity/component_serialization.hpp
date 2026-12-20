#pragma once

#include <stdexcept>
#include <unordered_set>
#include <tcbase/tc_log.hpp>
#include <tcbase/tc_trent.hpp>
#include <tcbase/tc_value_trent.hpp>
#include <termin/entity/component.hpp>

namespace termin {

    // Check an entire input tree before touching scene settings or allocating any entities.
    inline void check_component_types(const nos::trent& node) {
        if (!node.is_dict())
            return;
        if (node.contains("components") && node["components"].is_list()) {
            std::unordered_set<std::string> seen;
            for (const auto& component : node["components"].as_list()) {
                if (!component.is_dict() || !component.contains("type"))
                    continue;
                const auto type = component["type"].as_string_default("");
                if (!type.empty() && !seen.insert(type).second) {
                    const auto id = node["uuid"].as_string_default("");
                    tc::Log::error("[Entity] duplicate component type '%s' on '%s'", type.c_str(), id.c_str());
                    throw std::invalid_argument("duplicate component type '" + type + "' on entity '" + id + "'");
                }
            }
        }
        if (node.contains("children") && node["children"].is_list()) {
            for (const auto& child : node["children"].as_list())
                check_component_types(child);
        }
    }

    inline tc::trent serialize_component_record(tc_component* component) {
        const char* type = tc_component_type_name(component);
        if (!type || !type[0]) {
            tc::Log::warn("[Component] Cannot serialize a component without a type");
            return {};
        }

        const char* source_id = tc_component_ensure_source_id(component);
        if (!source_id) {
            tc::Log::error("[Component] Cannot serialize '%s' without a stable source id", type);
            return {};
        }
        tc::trent record;
        if (component->kind == TC_CXX_COMPONENT) {
            // UnknownComponent::serialize() supplies the missing type and its original payload.
            auto* object = CxxComponent::from_tc(component);
            if (!object) {
                tc::Log::error("[Component] Cannot serialize '%s' without a C++ object", type);
                return {};
            }
            record = tc::trent::adopt(object->serialize());
        } else {
            record["type"] = type;
            if (component->body) {
                if (!tc_inspect_has_type(type))
                    tc::Log::warn("[Component] No inspect registration for '%s'", type);
                record.set("data", tc::trent::adopt(serialize_component_data(component)));
            }
        }
        record["source_id"] = source_id;
        return record;
    }

    inline nos::trent serialize_entity_components(const Entity& entity) {
        nos::trent components;
        components.init(nos::trent::type::list);
        const size_t count = entity.component_count();
        for (size_t i = 0; i < count; ++i) {
            tc_component* component = entity.component_at(i);
            if (!component)
                continue;
            const auto record = serialize_component_record(component);
            if (!record.is_nil())
                components.push_back(tc::tc_value_to_trent(*record.raw()));
        }
        return components;
    }

} // namespace termin

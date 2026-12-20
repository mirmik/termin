#include <termin/entity/unknown_component.hpp>

#include <tc_inspect_cpp.hpp>
#include <termin/entity/component_registry.hpp>

extern "C" const char* tc_component_source_type(tc_component* component) {
    const char* type = tc_component_type_name(component);
    if (strcmp(type, "UnknownComponent") == 0) {
        auto* unknown = dynamic_cast<termin::UnknownComponent*>(termin::CxxComponent::from_tc(component));
        if (unknown && !unknown->original_type.empty())
            return unknown->original_type.c_str();
    }
    return type;
}

namespace termin {

    UnknownComponent::UnknownComponent()
        : CxxComponent("UnknownComponent") {
        set_enabled(false);
    }

    UnknownComponent::~UnknownComponent() {
        tc_value_free(&original_data);
    }

    tc_value UnknownComponent::serialize() const {
        tc_value result = tc_value_dict_new();

        if (!original_type.empty()) {
            tc_value_dict_set(&result, "type", tc_value_string(original_type.c_str()));
        } else {
            tc_value_dict_set(&result, "type", tc_value_string("UnknownComponent"));
        }

        tc_value data_copy = tc_value_copy(&original_data);
        tc_value_dict_set(&result, "data", data_copy);
        return result;
    }

    tc_value UnknownComponent::serialize_data() const {
        return tc_value_copy(&original_data);
    }

    void UnknownComponent::deserialize_data(const tc_value* data, tc_scene_handle scene) {
        (void)scene;
        tc_value_free(&original_data);
        if (data) {
            original_data = tc_value_copy(data);
        } else {
            original_data = tc_value_dict_new();
        }
    }

    namespace {

        void stage_unknown_component_inspect_fields(tc::InspectFacetBuilder& builder) {
            {
                tc::InspectFieldInfo info;
                info.type_name = "UnknownComponent";
                info.path = "original_type";
                info.label = "Original Type";
                info.kind = "string";
                info.is_inspectable = true;
                info.is_serializable = true;

                info.getter = [](void* obj) -> tc_value {
                    auto* c = static_cast<UnknownComponent*>(obj);
                    return tc_value_string(c->original_type.c_str());
                };

                info.setter = [](void* obj, tc_value value, void*) -> bool {
                    auto* c = static_cast<UnknownComponent*>(obj);
                    if (c->entity().valid())
                        return false;
                    if (value.type == TC_VALUE_STRING && value.data.s) {
                        c->original_type = value.data.s;
                        return true;
                    }
                    return false;
                };

                (void)builder.add_field(std::move(info));
            }

            {
                tc::InspectFieldInfo info;
                info.type_name = "UnknownComponent";
                info.path = "original_data";
                info.label = "Original Data";
                info.kind = "dict";
                info.is_inspectable = false;
                info.is_serializable = true;

                info.getter = [](void* obj) -> tc_value {
                    auto* c = static_cast<UnknownComponent*>(obj);
                    return tc_value_copy(&c->original_data);
                };

                info.setter = [](void* obj, tc_value value, void*) -> bool {
                    auto* c = static_cast<UnknownComponent*>(obj);
                    tc_value_free(&c->original_data);
                    c->original_data = tc_value_copy(&value);
                    return true;
                };

                (void)builder.add_field(std::move(info));
            }
        }

    } // namespace

    void UnknownComponent::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<UnknownComponent>(
            "UnknownComponent", "termin-scene", "CxxComponent");
        stage_unknown_component_inspect_fields(descriptor.inspect());
        (void)descriptor.commit();
    }

    void register_builtin_scene_component_types() {
        auto component = ComponentTypeDescriptorBuilder::abstract_native("Component", "termin-scene");
        stage_component_base_inspect_fields(component.inspect());
        (void)component.commit();
        auto cxx = ComponentTypeDescriptorBuilder::abstract_native("CxxComponent", "termin-scene", "Component");
        (void)cxx.commit();
        UnknownComponent::register_type();
    }

} // namespace termin

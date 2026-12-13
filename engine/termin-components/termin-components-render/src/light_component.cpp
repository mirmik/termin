#include "termin/lighting/light_component.hpp"

#include <cmath>
#include <numbers>

#include <tc_inspect_cpp.hpp>
#include <tcbase/tc_log.hpp>
#include <termin/entity/component_registry.hpp>

namespace termin {

    namespace {

        struct BakeModeChoice {
            tc_light_bake_mode mode;
            const char* value;
            const char* label;
        };
        constexpr BakeModeChoice BAKE_MODES[] = {
            {TC_LIGHT_BAKE_DYNAMIC, "dynamic", "Dynamic"},
            {TC_LIGHT_BAKE_MIXED, "mixed", "Mixed"},
            {TC_LIGHT_BAKE_BAKED, "baked", "Baked"},
        };

        bool set_cone_angle(double& angle, double value) {
            if (!std::isfinite(value) || value < 0 || value > std::numbers::pi) {
                tc::Log::error("[LightComponent] cone angle must be in [0, pi] radians");
                return false;
            }
            angle = value;
            return true;
        }

        void register_light_component_inspect_fields(tc::InspectFacetBuilder& builder);

    } // namespace

    // Light capability vtable callback
    static bool light_cap_get_data(tc_component* self, tc_light_data* out) {
        if (!self || !out)
            return false;
        CxxComponent* cxx = CxxComponent::from_tc(self);
        if (!cxx)
            return false;
        LightComponent* lc = static_cast<LightComponent*>(cxx);
        Light l = lc->to_light();

        out->bake_mode = lc->bake_mode();
        out->type = static_cast<tc_light_type>(l.type);
        out->color[0] = l.color.x;
        out->color[1] = l.color.y;
        out->color[2] = l.color.z;
        out->intensity = l.intensity;
        out->direction[0] = l.direction.x;
        out->direction[1] = l.direction.y;
        out->direction[2] = l.direction.z;
        out->position[0] = l.position.x;
        out->position[1] = l.position.y;
        out->position[2] = l.position.z;
        out->has_range = l.range.has_value();
        out->range = l.range.value_or(0.0);
        out->attenuation[0] = l.attenuation.constant;
        out->attenuation[1] = l.attenuation.linear;
        out->attenuation[2] = l.attenuation.quadratic;
        out->inner_angle = l.inner_angle;
        out->outer_angle = l.outer_angle;
        out->shadows.enabled = l.shadows.enabled;
        out->shadows.bias = l.shadows.bias;
        out->shadows.normal_bias = l.shadows.normal_bias;
        out->shadows.map_resolution = l.shadows.map_resolution;
        out->shadows.cascade_count = l.shadows.cascade_count;
        out->shadows.max_distance = l.shadows.max_distance;
        out->shadows.split_lambda = l.shadows.split_lambda;
        out->shadows.cascade_blend = l.shadows.cascade_blend;
        out->shadows.blend_distance = l.shadows.blend_distance;
        return true;
    }

    static const tc_light_vtable g_light_vtable = {
        .get_light_data = light_cap_get_data,
    };

    LightComponent::LightComponent()
        : CxxComponent("LightComponent") {
        tc_light_capability_attach(&_c, &g_light_vtable, this);
    }

    std::string LightComponent::get_light_type_str() const {
        return light_type_to_string(light_type);
    }

    void LightComponent::set_light_type_str(const std::string& type) {
        light_type = light_type_from_string(type);
    }

    const char* LightComponent::get_bake_mode_str() const {
        return BAKE_MODES[bake_mode_].value;
    }

    bool LightComponent::set_bake_mode_str(std::string_view mode) {
        for (const auto& choice : BAKE_MODES) {
            if (mode == choice.value) {
                bake_mode_ = choice.mode;
                return true;
            }
        }
        tc::Log::error("[LightComponent] bake_mode must be dynamic, mixed or baked");
        return false;
    }

    bool LightComponent::set_range(double value) {
        if (!std::isfinite(value) || value < 0) {
            tc::Log::error("[LightComponent] range must be finite and non-negative");
            return false;
        }
        range_ = value;
        return true;
    }

    bool LightComponent::set_attenuation(AttenuationCoefficients value) {
        if (!std::isfinite(value.constant) || !std::isfinite(value.linear) || !std::isfinite(value.quadratic) ||
            value.constant < 0 || value.linear < 0 || value.quadratic < 0 ||
            (value.constant == 0 && value.linear == 0 && value.quadratic == 0)) {
            tc::Log::error("[LightComponent] attenuation requires non-negative finite coefficients and a nonzero term");
            return false;
        }
        attenuation_ = value;
        return true;
    }

    bool LightComponent::set_inner_angle(double value) {
        return set_cone_angle(inner_angle_, value);
    }

    bool LightComponent::set_outer_angle(double value) {
        return set_cone_angle(outer_angle_, value);
    }

    Light LightComponent::to_light() const {
        Light l;
        l.type = light_type;
        l.color = color;
        l.intensity = intensity;
        if (range_ > 0)
            l.range = range_;
        l.attenuation = attenuation_;
        l.inner_angle = inner_angle_;
        l.outer_angle = outer_angle_;
        l.shadows = shadows;

        if (entity().valid()) {
            const GeneralTransform3 transform = entity().transform();
            l.direction = transform.global_rotation().rotate(Vec3(0.0, 1.0, 0.0));
            l.position = transform.global_position();
        }

        return l;
    }

    void LightComponent::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<LightComponent>(
            "LightComponent", "termin-components-render", "CxxComponent");
        descriptor.category("Rendering");
        register_light_component_inspect_fields(descriptor.inspect());
        (void)descriptor.commit();
    }

    namespace {

        void register_bake_mode_field(tc::InspectFacetBuilder& builder) {
            auto info = tc::make_inspect_field_info({"LightComponent", "bake_mode", "Bake Mode", "string"});
            for (const auto& choice : BAKE_MODES)
                info.choices.push_back({choice.value, choice.label});
            info.getter = [](void* obj) {
                return tc_value_string(static_cast<LightComponent*>(obj)->get_bake_mode_str());
            };
            info.setter = [](void* obj, tc_value value, void*) {
                if (value.type != TC_VALUE_STRING || !value.data.s) {
                    tc::Log::error("[LightComponent] bake_mode requires a string");
                    return false;
                }
                return static_cast<LightComponent*>(obj)->set_bake_mode_str(value.data.s);
            };
            (void)builder.add_field(std::move(info));
        }

        void register_light_scalar(tc::InspectFacetBuilder& builder,
                                   const tc::InspectFieldSpec& spec,
                                   double (LightComponent::*getter)() const,
                                   bool (LightComponent::*setter)(double)) {
            auto info = tc::make_inspect_field_info(spec);
            info.getter = [getter](void* obj) {
                return tc_value_double((static_cast<LightComponent*>(obj)->*getter)());
            };
            info.setter = [setter](void* obj, tc_value value, void*) {
                return tc::tc_value_is_numeric(&value) &&
                       (static_cast<LightComponent*>(obj)->*setter)(tc::tc_value_to_double(&value));
            };
            (void)builder.add_field(std::move(info));
        }

        void register_light_falloff_fields(tc::InspectFacetBuilder& builder) {
            register_light_scalar(builder,
                                  {"LightComponent", "range", "Range (0 = unlimited)", "double", 0, 1e9, 0.1},
                                  &LightComponent::range,
                                  &LightComponent::set_range);
            register_light_scalar(builder,
                                  {"LightComponent", "inner_angle", "Inner Angle (rad)", "double", 0, std::numbers::pi},
                                  &LightComponent::inner_angle,
                                  &LightComponent::set_inner_angle);
            register_light_scalar(builder,
                                  {"LightComponent", "outer_angle", "Outer Angle (rad)", "double", 0, std::numbers::pi},
                                  &LightComponent::outer_angle,
                                  &LightComponent::set_outer_angle);

            auto info = tc::make_inspect_field_info(
                {"LightComponent", "attenuation", "Attenuation (constant, linear, quadratic)", "vec3", 0, 1e9});
            info.getter = [](void* obj) {
                const auto& a = static_cast<LightComponent*>(obj)->attenuation();
                tc_value list = tc_value_list_new();
                tc_value_list_push(&list, tc_value_double(a.constant));
                tc_value_list_push(&list, tc_value_double(a.linear));
                tc_value_list_push(&list, tc_value_double(a.quadratic));
                return list;
            };
            info.setter = [](void* obj, tc_value value, void*) {
                if (value.type != TC_VALUE_LIST || tc_value_list_size(&value) != 3)
                    return false;
                const auto* v = value.data.list.items;
                if (!tc::tc_value_is_numeric(v) || !tc::tc_value_is_numeric(v + 1) || !tc::tc_value_is_numeric(v + 2))
                    return false;
                return static_cast<LightComponent*>(obj)->set_attenuation(
                    {tc::tc_value_to_double(v), tc::tc_value_to_double(v + 1), tc::tc_value_to_double(v + 2)});
            };
            (void)builder.add_field(std::move(info));
        }

        void register_light_type_field(tc::InspectFacetBuilder& builder) {
            tc::InspectFieldInfo info;
            info.type_name = "LightComponent";
            info.path = "light_type";
            info.label = "Light Type";
            info.kind = "string";

            info.choices.push_back({"directional", "Directional"});
            info.choices.push_back({"point", "Point"});
            info.choices.push_back({"spot", "Spot"});

            info.getter = [](void* obj) -> tc_value {
                auto* c = static_cast<LightComponent*>(obj);
                return tc_value_string(c->get_light_type_str().c_str());
            };

            info.setter = [](void* obj, tc_value value, void*) -> bool {
                auto* c = static_cast<LightComponent*>(obj);
                if (value.type == TC_VALUE_STRING && value.data.s) {
                    c->set_light_type_str(value.data.s);
                    return true;
                }
                if (value.type == TC_VALUE_INT) {
                    c->light_type = static_cast<LightType>(value.data.i);
                    return true;
                }
                return false;
            };

            (void)builder.add_field(std::move(info));
        }

        void register_light_color_field(tc::InspectFacetBuilder& builder) {
            tc::InspectFieldInfo info;
            info.type_name = "LightComponent";
            info.path = "color";
            info.label = "Color";
            info.kind = "color";

            info.getter = [](void* obj) -> tc_value {
                auto* c = static_cast<LightComponent*>(obj);
                tc_value list = tc_value_list_new();
                tc_value_list_push(&list, tc_value_double(c->color.x));
                tc_value_list_push(&list, tc_value_double(c->color.y));
                tc_value_list_push(&list, tc_value_double(c->color.z));
                return list;
            };

            info.setter = [](void* obj, tc_value value, void*) -> bool {
                auto* c = static_cast<LightComponent*>(obj);
                if (value.type == TC_VALUE_LIST && tc_value_list_size(&value) >= 3) {
                    tc_value* r = tc_value_list_get(&value, 0);
                    tc_value* g = tc_value_list_get(&value, 1);
                    tc_value* b = tc_value_list_get(&value, 2);
                    auto get_double = [](tc_value* v) -> double {
                        if (!v)
                            return 0.0;
                        if (v->type == TC_VALUE_DOUBLE)
                            return v->data.d;
                        if (v->type == TC_VALUE_FLOAT)
                            return v->data.f;
                        if (v->type == TC_VALUE_INT)
                            return static_cast<double>(v->data.i);
                        return 0.0;
                    };
                    c->color = Vec3(get_double(r), get_double(g), get_double(b));
                    return true;
                }
                return false;
            };

            (void)builder.add_field(std::move(info));
        }

        void register_light_shadow_fields(tc::InspectFacetBuilder& builder) {
            {
                tc::InspectFieldInfo info;
                info.type_name = "LightComponent";
                info.path = "shadows_enabled";
                info.label = "Cast Shadows";
                info.kind = "bool";
                info.getter = [](void* obj) -> tc_value {
                    auto* c = static_cast<LightComponent*>(obj);
                    return tc_value_bool(c->shadows.enabled);
                };
                info.setter = [](void* obj, tc_value value, void*) -> bool {
                    auto* c = static_cast<LightComponent*>(obj);
                    if (value.type == TC_VALUE_BOOL) {
                        c->shadows.enabled = value.data.b;
                        return true;
                    }
                    if (value.type == TC_VALUE_INT) {
                        c->shadows.enabled = value.data.i != 0;
                        return true;
                    }
                    return false;
                };
                (void)builder.add_field(std::move(info));
            }

            {
                tc::InspectFieldInfo info;
                info.type_name = "LightComponent";
                info.path = "shadows_bias";
                info.label = "Shadow Bias";
                info.kind = "double";
                info.min = 0.0;
                info.max = 1.0;
                info.step = 0.0005;
                info.getter = [](void* obj) -> tc_value {
                    auto* c = static_cast<LightComponent*>(obj);
                    return tc_value_double(c->shadows.bias);
                };
                info.setter = [](void* obj, tc_value value, void*) -> bool {
                    auto* c = static_cast<LightComponent*>(obj);
                    if (value.type == TC_VALUE_DOUBLE)
                        c->shadows.bias = value.data.d;
                    if (value.type == TC_VALUE_FLOAT)
                        c->shadows.bias = static_cast<double>(value.data.f);
                    if (value.type == TC_VALUE_INT)
                        c->shadows.bias = static_cast<double>(value.data.i);
                    return value.type == TC_VALUE_DOUBLE || value.type == TC_VALUE_FLOAT || value.type == TC_VALUE_INT;
                };
                (void)builder.add_field(std::move(info));
            }

            {
                tc::InspectFieldInfo info;
                info.type_name = "LightComponent";
                info.path = "shadows_normal_bias";
                info.label = "Shadow Slope Bias";
                info.kind = "double";
                info.min = 0.0;
                info.max = 10.0;
                info.step = 0.05;
                info.getter = [](void* obj) -> tc_value {
                    auto* c = static_cast<LightComponent*>(obj);
                    return tc_value_double(c->shadows.normal_bias);
                };
                info.setter = [](void* obj, tc_value value, void*) -> bool {
                    auto* c = static_cast<LightComponent*>(obj);
                    if (value.type == TC_VALUE_DOUBLE)
                        c->shadows.normal_bias = value.data.d;
                    if (value.type == TC_VALUE_FLOAT)
                        c->shadows.normal_bias = static_cast<double>(value.data.f);
                    if (value.type == TC_VALUE_INT)
                        c->shadows.normal_bias = static_cast<double>(value.data.i);
                    return value.type == TC_VALUE_DOUBLE || value.type == TC_VALUE_FLOAT || value.type == TC_VALUE_INT;
                };
                (void)builder.add_field(std::move(info));
            }

            {
                tc::InspectFieldInfo info;
                info.type_name = "LightComponent";
                info.path = "shadows_map_resolution";
                info.label = "Shadow Resolution";
                info.kind = "int";
                info.min = 256;
                info.max = 4096;
                info.step = 256;
                info.getter = [](void* obj) -> tc_value {
                    auto* c = static_cast<LightComponent*>(obj);
                    return tc_value_int(c->shadows.map_resolution);
                };
                info.setter = [](void* obj, tc_value value, void*) -> bool {
                    auto* c = static_cast<LightComponent*>(obj);
                    if (value.type == TC_VALUE_INT)
                        c->shadows.map_resolution = static_cast<int>(value.data.i);
                    if (value.type == TC_VALUE_FLOAT)
                        c->shadows.map_resolution = static_cast<int>(value.data.f);
                    if (value.type == TC_VALUE_DOUBLE)
                        c->shadows.map_resolution = static_cast<int>(value.data.d);
                    return value.type == TC_VALUE_INT || value.type == TC_VALUE_FLOAT || value.type == TC_VALUE_DOUBLE;
                };
                (void)builder.add_field(std::move(info));
            }

            {
                tc::InspectFieldInfo info;
                info.type_name = "LightComponent";
                info.path = "cascade_count";
                info.label = "Cascade Count";
                info.kind = "int";
                info.min = 1;
                info.max = 4;
                info.step = 1;
                info.getter = [](void* obj) -> tc_value {
                    auto* c = static_cast<LightComponent*>(obj);
                    return tc_value_int(c->shadows.cascade_count);
                };
                info.setter = [](void* obj, tc_value value, void*) -> bool {
                    auto* c = static_cast<LightComponent*>(obj);
                    if (value.type == TC_VALUE_INT)
                        c->shadows.cascade_count = static_cast<int>(value.data.i);
                    if (value.type == TC_VALUE_FLOAT)
                        c->shadows.cascade_count = static_cast<int>(value.data.f);
                    if (value.type == TC_VALUE_DOUBLE)
                        c->shadows.cascade_count = static_cast<int>(value.data.d);
                    return value.type == TC_VALUE_INT || value.type == TC_VALUE_FLOAT || value.type == TC_VALUE_DOUBLE;
                };
                (void)builder.add_field(std::move(info));
            }

            {
                tc::InspectFieldInfo info;
                info.type_name = "LightComponent";
                info.path = "max_distance";
                info.label = "Max Distance";
                info.kind = "float";
                info.min = 1.0;
                info.max = 1000.0;
                info.step = 10.0;
                info.getter = [](void* obj) -> tc_value {
                    auto* c = static_cast<LightComponent*>(obj);
                    return tc_value_float(c->shadows.max_distance);
                };
                info.setter = [](void* obj, tc_value value, void*) -> bool {
                    auto* c = static_cast<LightComponent*>(obj);
                    if (value.type == TC_VALUE_FLOAT)
                        c->shadows.max_distance = value.data.f;
                    if (value.type == TC_VALUE_DOUBLE)
                        c->shadows.max_distance = static_cast<float>(value.data.d);
                    if (value.type == TC_VALUE_INT)
                        c->shadows.max_distance = static_cast<float>(value.data.i);
                    return value.type == TC_VALUE_FLOAT || value.type == TC_VALUE_DOUBLE || value.type == TC_VALUE_INT;
                };
                (void)builder.add_field(std::move(info));
            }

            {
                tc::InspectFieldInfo info;
                info.type_name = "LightComponent";
                info.path = "split_lambda";
                info.label = "Split Lambda";
                info.kind = "float";
                info.min = 0.0;
                info.max = 1.0;
                info.step = 0.1;
                info.getter = [](void* obj) -> tc_value {
                    auto* c = static_cast<LightComponent*>(obj);
                    return tc_value_float(c->shadows.split_lambda);
                };
                info.setter = [](void* obj, tc_value value, void*) -> bool {
                    auto* c = static_cast<LightComponent*>(obj);
                    if (value.type == TC_VALUE_FLOAT)
                        c->shadows.split_lambda = value.data.f;
                    if (value.type == TC_VALUE_DOUBLE)
                        c->shadows.split_lambda = static_cast<float>(value.data.d);
                    if (value.type == TC_VALUE_INT)
                        c->shadows.split_lambda = static_cast<float>(value.data.i);
                    return value.type == TC_VALUE_FLOAT || value.type == TC_VALUE_DOUBLE || value.type == TC_VALUE_INT;
                };
                (void)builder.add_field(std::move(info));
            }

            {
                tc::InspectFieldInfo info;
                info.type_name = "LightComponent";
                info.path = "cascade_blend";
                info.label = "Cascade Blend";
                info.kind = "bool";
                info.getter = [](void* obj) -> tc_value {
                    auto* c = static_cast<LightComponent*>(obj);
                    return tc_value_bool(c->shadows.cascade_blend);
                };
                info.setter = [](void* obj, tc_value value, void*) -> bool {
                    auto* c = static_cast<LightComponent*>(obj);
                    if (value.type == TC_VALUE_BOOL) {
                        c->shadows.cascade_blend = value.data.b;
                        return true;
                    }
                    if (value.type == TC_VALUE_INT) {
                        c->shadows.cascade_blend = value.data.i != 0;
                        return true;
                    }
                    return false;
                };
                (void)builder.add_field(std::move(info));
            }
        }

        void register_light_component_inspect_fields(tc::InspectFacetBuilder& builder) {
            register_light_type_field(builder);
            register_bake_mode_field(builder);
            register_light_color_field(builder);
            tc::stage_inspect_field(builder,
                                    &LightComponent::intensity,
                                    "LightComponent",
                                    "intensity",
                                    "Intensity",
                                    "double",
                                    0.0,
                                    100.0,
                                    0.1);
            register_light_falloff_fields(builder);
            register_light_shadow_fields(builder);
        }

    } // namespace

} // namespace termin

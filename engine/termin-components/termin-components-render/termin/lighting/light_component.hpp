#pragma once

#include <string_view>

#include <core/tc_light_capability.h>
#include <termin/entity/component.hpp>
#include <termin/export.hpp>
#include <termin/geom/vec3.hpp>
#include <termin/lighting/light.hpp>

namespace termin {

    class ENTITY_API LightComponent : public CxxComponent {
        tc_light_bake_mode bake_mode_ = TC_LIGHT_BAKE_DYNAMIC;
        double range_ = 0.0; // Zero means unlimited in the scene format and inspector.
        AttenuationCoefficients attenuation_;
        double inner_angle_ = Light{}.inner_angle;
        double outer_angle_ = Light{}.outer_angle;

    public:
        LightType light_type = LightType::Directional;
        Vec3 color = Vec3(1.0, 1.0, 1.0);
        double intensity = 1.0;
        LightShadowParams shadows;

    public:
        LightComponent();
        static void register_type();

        std::string get_light_type_str() const;
        void set_light_type_str(const std::string& type);

        tc_light_bake_mode bake_mode() const {
            return bake_mode_;
        }
        const char* get_bake_mode_str() const;
        bool set_bake_mode_str(std::string_view mode);

        double range() const {
            return range_;
        }
        bool set_range(double value);
        const AttenuationCoefficients& attenuation() const {
            return attenuation_;
        }
        bool set_attenuation(AttenuationCoefficients value);
        double inner_angle() const {
            return inner_angle_;
        }
        bool set_inner_angle(double value);
        double outer_angle() const {
            return outer_angle_;
        }
        bool set_outer_angle(double value);

        bool get_shadows_enabled() const {
            return shadows.enabled;
        }
        void set_shadows_enabled(bool v) {
            shadows.enabled = v;
        }

        double get_shadows_bias() const {
            return shadows.bias;
        }
        void set_shadows_bias(double v) {
            shadows.bias = v;
        }

        double get_shadows_normal_bias() const {
            return shadows.normal_bias;
        }
        void set_shadows_normal_bias(double v) {
            shadows.normal_bias = v;
        }

        int get_shadows_map_resolution() const {
            return shadows.map_resolution;
        }
        void set_shadows_map_resolution(int v) {
            shadows.map_resolution = v;
        }

        int get_cascade_count() const {
            return shadows.cascade_count;
        }
        void set_cascade_count(int v) {
            shadows.cascade_count = v;
        }

        float get_max_distance() const {
            return shadows.max_distance;
        }
        void set_max_distance(float v) {
            shadows.max_distance = v;
        }

        float get_split_lambda() const {
            return shadows.split_lambda;
        }
        void set_split_lambda(float v) {
            shadows.split_lambda = v;
        }

        bool get_cascade_blend() const {
            return shadows.cascade_blend;
        }
        void set_cascade_blend(bool v) {
            shadows.cascade_blend = v;
        }

        Light to_light() const;
    };

} // namespace termin

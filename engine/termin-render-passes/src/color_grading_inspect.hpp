#pragma once

#include <tc_inspect_cpp.hpp>
#include <termin/render/color_grading_settings.hpp>

namespace termin {

    // The member pointers must be adjusted to the concrete owner. Inspect
    // receives a pointer to the complete pass or component, not the settings base.
    template <class Owner>
    void register_grading_fields(tc::InspectFacetBuilder& inspect, const char* type) {
        const auto scalar = [&](float Owner::*field, const char* path, const char* label, float min, float max) {
            tc::stage_inspect_field(inspect, field, type, path, label, "float", min, max);
        };
        scalar(&Owner::exposure_ev, "exposure_ev", "Exposure (EV)", -16, 16);
        scalar(&Owner::temperature, "temperature", "Temperature", -1, 1);
        scalar(&Owner::tint, "tint", "Tint", -1, 1);
        scalar(&Owner::contrast, "contrast", "Contrast", 0, 4);
        scalar(&Owner::saturation, "saturation", "Saturation", 0, 4);
        tc::stage_inspect_field<Owner, Vec3>(inspect, &Owner::lift, type, "lift", "Lift", "vec3");
        tc::stage_inspect_field<Owner, Vec3>(inspect, &Owner::gamma, type, "gamma", "Gamma", "vec3");
        tc::stage_inspect_field<Owner, Vec3>(inspect, &Owner::gain, type, "gain", "Gain", "vec3");
        tc::stage_inspect_field_choices<Owner, int>(inspect, &Owner::method, type, "method", "Tone Curve", "int",
                                                     {{"0", "ACES"}, {"1", "Reinhard"}, {"2", "None"}});
        scalar(&Owner::lut_weight, "lut_weight", "LUT Weight", 0, 1);
    }

} // namespace termin

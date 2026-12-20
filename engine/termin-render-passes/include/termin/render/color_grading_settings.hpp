#pragma once

#include <termin/geom/vec3.hpp>
#include <termin/render/tonemap_pass.hpp>

namespace termin {

    // Plain per-view values. The graph owns the LUT and its GPU representation.
    struct ColorGradingSettings {
        float exposure_ev = 0.0f;
        float temperature = 0.0f;
        float tint = 0.0f;
        float contrast = 1.0f;
        float saturation = 1.0f;
        Vec3 lift{0, 0, 0};
        Vec3 gamma{1, 1, 1};
        Vec3 gain{1, 1, 1};
        int method = static_cast<int>(TonemapMethod::ACES);
        float lut_weight = 0.0f;
    };

} // namespace termin

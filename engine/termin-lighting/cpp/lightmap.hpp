#pragma once

#include "static_visibility.hpp"

namespace termin::bake {

    // One UV per index, in nonempty section order. Source vertices remain
    // untouched even when a shared corner belongs to several charts.
    struct LightmapLayout {
        size_t width, height, charts;
        std::vector<float> uv;
    };

    constexpr size_t lightmap_limit = 4096;

    LightmapLayout lightmap_layout(const float* vertices,
                                   size_t triangle_count,
                                   std::span<const size_t> section_counts,
                                   double density,
                                   std::span<const double> section_scales);

    struct LightmapStats {
        static constexpr size_t positions = 4;
        size_t texels = 0;
        size_t seam_samples = 0;
        size_t guarded = 0;
        size_t recovered = 0;
        size_t center_only = 0;
        struct Recovery {
            uint32_t face;
            size_t texels, x, y;
            Vec3 point;
        };
        std::vector<Recovery> examples;
    };

    LightmapStats trace_lightmap(const StaticVisibility& visibility,
                                 const float* vertices,
                                 const float* uv,
                                 size_t receiver_count,
                                 size_t width,
                                 size_t height,
                                 const StaticVisibility::TransportSettings& settings,
                                 float* pixels,
                                 std::span<const size_t> section_counts);

} // namespace termin::bake

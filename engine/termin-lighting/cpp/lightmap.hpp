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
                                   double density);

    size_t trace_lightmap(const StaticVisibility& visibility,
                          const float* vertices,
                          const float* uv,
                          size_t width,
                          size_t height,
                          const StaticVisibility::TransportSettings& settings,
                          float* pixels);

} // namespace termin::bake

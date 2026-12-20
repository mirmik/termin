#pragma once

#include "lightmap.hpp"
#include <limits>

namespace termin::bake {
    // Each entry is 3 * adjacent triangle + its local side, or SIZE_MAX.
    // Always build this table for one nonempty mesh section at a time.
    using Neighbors = std::array<size_t, 3>;
    std::vector<Neighbors> lightmap_adjacency(const float* vertices, std::span<Vec3> normals);

    struct Sample {
        uint32_t face = UINT32_MAX;
        float u = 0, v = 0;
    };

    struct Texel : Sample {
        float distance2 = std::numeric_limits<float>::infinity();
    };

    StaticVisibility::Receiver
    lightmap_receiver(const float* vertices, const StaticVisibility::TransportSettings& settings, Sample sample);

    size_t stitch_lightmap(const StaticVisibility& visibility,
                           const float* vertices,
                           const float* uv,
                           size_t width,
                           size_t height,
                           const StaticVisibility::TransportSettings& settings,
                           std::span<const Texel> cover,
                           std::span<const size_t> section_counts,
                           float* pixels);
} // namespace termin::bake

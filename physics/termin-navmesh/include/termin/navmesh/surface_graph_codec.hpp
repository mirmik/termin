#pragma once

#include <span>
#include <termin/navmesh/surface_graph_builder.hpp>

namespace termin {
    // The local graph is bound to the exact original (pre-Detour-init) tile bytes.
    // Malformed data and mismatched tiles throw std::runtime_error.
    TERMIN_NAVMESH_COMPONENTS_API std::vector<unsigned char> encode_surface_graph(const BakedSurfaceGraph& baked,
                                                                                  std::span<const unsigned char> tile);
    TERMIN_NAVMESH_COMPONENTS_API BakedSurfaceGraph decode_surface_graph(std::span<const unsigned char> data,
                                                                         std::span<const unsigned char> tile,
                                                                         const DetourSurfaceSnapshot& mesh);
    TERMIN_NAVMESH_COMPONENTS_API BakedSurfaceGraph decode_surface_graph(std::span<const unsigned char> data,
                                                                         std::span<const unsigned char> tile);
} // namespace termin

#pragma once

#include <memory>
#include <span>
#include <termin/navmesh/surface_graph_builder.hpp>
#include <termin/navmesh/tc_navmesh.h>

namespace termin {
    // Validate before publishing either half of the asset to the registry.
    TERMIN_NAVMESH_COMPONENTS_API void
    set_baked_navmesh_tile(tc_navmesh& resource, const tc_navmesh_tile& tile, std::span<const unsigned char> encoded);
    // Raw Detour tiles (including version 2 assets) have no offline graph.
    TERMIN_NAVMESH_COMPONENTS_API std::shared_ptr<const BakedSurfaceGraph>
    resource_surface_graph(tc_navmesh& resource, const DetourSurfaceSnapshot& snapshot);
} // namespace termin

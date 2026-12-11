#pragma once

#include <termin/navmesh/recast_navmesh_bake.hpp>

namespace termin {

    bool carve_recast_obstacles(rcCompactHeightfield& field,
                                std::span<const std::unique_ptr<colliders::ColliderPrimitive>> obstacles);

} // namespace termin

#include "recast_navmesh_obstacles.hpp"

#include <algorithm>
#include <cmath>
#include <termin/colliders/colliders.hpp>

namespace termin {

    namespace {

        int grid_index(double position, double origin, double cell_size, int size) {
            return static_cast<int>(std::clamp(std::floor((position - origin) / cell_size), 0.0, double(size)));
        }

        bool carve_obstacle(rcCompactHeightfield& field, const colliders::ColliderPrimitive& obstacle) {
            const AABB bounds = obstacle.aabb();
            if (!bounds.is_valid() || bounds.size().min_component() <= 0.0) {
                return false;
            }
            const double cell_size = field.cs;
            const double half_cell = cell_size * 0.5;
            const double height = std::max(field.walkableHeight, 1) * static_cast<double>(field.ch);
            // Inside this pass, colliders stay in Termin bake space (Z up).
            const int min_x = grid_index(bounds.min_point.x, field.bmin[0], cell_size, field.width);
            const int max_x = grid_index(bounds.max_point.x, field.bmin[0], cell_size, field.width);
            const int min_y = grid_index(bounds.min_point.y, field.bmin[2], cell_size, field.height);
            const int max_y = grid_index(bounds.max_point.y, field.bmin[2], cell_size, field.height);

            colliders::BoxCollider cell_volume(Vec3{half_cell, half_cell, height * 0.5});
            for (int y = min_y; y <= max_y && y < field.height; ++y) {
                cell_volume.transform.lin.y = field.bmin[2] + y * cell_size + half_cell;
                for (int x = min_x; x <= max_x && x < field.width; ++x) {
                    cell_volume.transform.lin.x = field.bmin[0] + x * cell_size + half_cell;
                    const rcCompactCell& cell = field.cells[x + y * field.width];
                    for (unsigned int i = cell.index; i < cell.index + cell.count; ++i) {
                        if (field.areas[i] == RC_NULL_AREA) {
                            continue;
                        }
                        const double floor = field.bmin[1] + field.spans[i].y * static_cast<double>(field.ch);
                        if (floor >= bounds.max_point.z || floor + height <= bounds.min_point.z) {
                            continue;
                        }
                        cell_volume.transform.lin.z = floor + height * 0.5;
                        if (cell_volume.closest_to_collider(obstacle).colliding()) {
                            field.areas[i] = RC_NULL_AREA;
                        }
                    }
                }
            }
            return true;
        }

    } // namespace

    bool carve_recast_obstacles(rcCompactHeightfield& field,
                                std::span<const std::unique_ptr<colliders::ColliderPrimitive>> obstacles) {
        for (const auto& obstacle : obstacles) {
            if (!obstacle || !carve_obstacle(field, *obstacle)) {
                return false;
            }
        }
        return true;
    }

} // namespace termin

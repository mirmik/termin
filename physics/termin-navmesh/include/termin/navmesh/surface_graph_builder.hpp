#pragma once
#include <memory>
#include <termin/geom/pose3.hpp>
#include <termin/navmesh/detour_surface_snapshot.hpp>
#include <termin/navmesh/surface_navigation.hpp>
#include <utility>
namespace termin {
    struct SurfaceBoundary {
        size_t face;
        Vec3 a, b;
    };
    // Asset-local data. Surface instance and generation belong to the world.
    struct BakedSurfaceGraph {
        SurfaceGraph graph;
        std::vector<SurfaceBoundary> boundaries;
        std::vector<std::pair<uint64_t, uint64_t>> neighbors; // Sorted directed ground polygon links.
    };
    struct SurfaceInstance {
        std::shared_ptr<const BakedSurfaceGraph> baked;
        Pose3 frame;
        uint64_t generation;
    };
    struct SurfaceGraphSource {
        const DetourSurfaceSnapshot* mesh = nullptr;
        Pose3 frame;
    };
    struct SurfaceGraphSeam {
        size_t from = 0, to = 0;
        Vec3 start_a, start_b, end_a, end_b; // Same common frame as graph.
        double max_extension = 0.75;
        bool bidirectional = true;
    };
    TERMIN_NAVMESH_COMPONENTS_API BakedSurfaceGraph bake_surface_graph(const DetourSurfaceSnapshot& mesh);
    TERMIN_NAVMESH_COMPONENTS_API SurfaceGraph stitch_surface_graph(const std::vector<SurfaceInstance>& sources,
                                                                    const std::vector<SurfaceGraphSeam>& seams);
    // Convenience for callers with transient snapshots, including procedural meshes.
    TERMIN_NAVMESH_COMPONENTS_API SurfaceGraph build_surface_graph(const std::vector<SurfaceGraphSource>& sources,
                                                                   const std::vector<SurfaceGraphSeam>& seams);
} // namespace termin

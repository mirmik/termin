#pragma once

#include <memory>
#include <string>
#include <vector>

#include <termin/entity/component.hpp>
#include <termin/navmesh/detour_query_session.hpp>
#include <termin/navmesh/tc_navmesh.h>
#include <termin/navmesh/termin_navmesh_components_api.hpp>

namespace termin {
    struct BakedSurfaceGraph;

    class TERMIN_NAVMESH_COMPONENTS_API DetourPathfindingWorldComponent : public CxxComponent {
    private:
        mutable std::string _loaded_navmesh_uuid;
        std::uint32_t _loaded_version = 0;
        mutable bool _load_failed = false;
        tc_navmesh_handle _loaded_navmesh_handle = tc_navmesh_handle_invalid();
        std::uint32_t _loaded_tile_version = 0;
        std::vector<std::vector<unsigned char>> _tile_blobs;
        DetourQuerySession _query_session;

    public:
        std::string navmesh_uuid;
        Vec3f query_extents{2.0f, 4.0f, 2.0f};
        int max_polys = 256;
        int max_straight_path = 256;

        DetourPathfindingWorldComponent();
        ~DetourPathfindingWorldComponent() override;

        static void register_type();

        void on_scene_active() override;
        void on_removed() override;

        bool rebuild();
        void clear();
        bool is_ready() const;

        // Ensures tile and handle generation changes are reflected before exposing geometry.
        const DetourSurfaceSnapshot* surface_snapshot();
        std::shared_ptr<const BakedSurfaceGraph> surface_graph();
        std::uint64_t generation() const {
            return _query_session.generation();
        }

        std::vector<Vec3f> find_path(const Vec3f& start, const Vec3f& end);

        DetourPathResult find_detailed_path(const Vec3f& start, const Vec3f& end);

        DetourRaycastResult raycast(const Vec3f& start, const Vec3f& end);

        DetourClosestPointResult closest_point(const Vec3f& point);

        std::vector<Vec3f> find_path_world(const Pose3& bake_frame, const Vec3f& start, const Vec3f& end);

        DetourPathResult find_detailed_path_world(const Pose3& bake_frame, const Vec3f& start, const Vec3f& end);

        DetourRaycastResult raycast_world(const Pose3& bake_frame, const Vec3f& start, const Vec3f& end);

        DetourClosestPointResult closest_point_world(const Pose3& bake_frame, const Vec3f& point);

    private:
        bool ensure_query_loaded();
        void sync_query_settings();
    };

} // namespace termin

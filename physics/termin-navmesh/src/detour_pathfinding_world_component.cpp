#include <termin/navmesh/detour_pathfinding_world_component.hpp>

#include <algorithm>
#include <tcbase/tc_log.hpp>
#include <termin/entity/component_registry.hpp>
#include <termin/navmesh/detour_navmesh_asset_utils.hpp>
#include <termin/navmesh/pathfinding_world.hpp>
#include <termin/navmesh/surface_graph_resource.hpp>
#include <termin/navmesh/tc_navmesh_handle.hpp>
#include <termin/tc_scene.hpp>
#include <utility>

namespace termin {

    DetourPathfindingWorldComponent::DetourPathfindingWorldComponent()
        : CxxComponent("DetourPathfindingWorldComponent") {}

    DetourPathfindingWorldComponent::~DetourPathfindingWorldComponent() {
        on_removed();
        clear();
    }

    void DetourPathfindingWorldComponent::on_scene_active() {
        PathfindingWorld::ensure_scene(_c.lifecycle_scene);
    }

    void DetourPathfindingWorldComponent::on_removed() {
        const Entity owner = entity();
        if (!owner.valid()) {
            return;
        }

        PathfindingWorld* world = PathfindingWorld::from_scene(owner.scene().handle());
        if (world) {
            world->remove(this);
        }
    }

    void DetourPathfindingWorldComponent::sync_query_settings() {
        _query_session.query_extents = query_extents;
        _query_session.max_polys = max_polys;
        _query_session.max_straight_path = max_straight_path;
    }

    void DetourPathfindingWorldComponent::clear() {
        _query_session.clear();
        _tile_blobs.clear();
        _loaded_navmesh_uuid.clear();
        _loaded_version = 0;
        _loaded_navmesh_handle = tc_navmesh_handle_invalid();
        _loaded_tile_version = 0;
        _load_failed = false;
    }

    bool DetourPathfindingWorldComponent::is_ready() const {
        const tc_navmesh_handle handle = tc_navmesh_find(navmesh_uuid.c_str());
        const tc_navmesh* resource = tc_navmesh_get(handle);
        return _query_session.is_ready() && _loaded_navmesh_uuid == navmesh_uuid && resource && resource->is_loaded &&
               tc_navmesh_handle_eq(handle, _loaded_navmesh_handle) && resource->tile_version == _loaded_tile_version;
    }

    const DetourSurfaceSnapshot* DetourPathfindingWorldComponent::surface_snapshot() {
        return ensure_query_loaded() ? &_query_session.surface_snapshot() : nullptr;
    }

    std::shared_ptr<const BakedSurfaceGraph> DetourPathfindingWorldComponent::surface_graph() {
        if (!ensure_query_loaded())
            return {};
        return resource_surface_graph(*tc_navmesh_get(_loaded_navmesh_handle), _query_session.surface_snapshot());
    }

    bool DetourPathfindingWorldComponent::rebuild() {
        clear();
        return ensure_query_loaded();
    }

    bool DetourPathfindingWorldComponent::ensure_query_loaded() {
        if (navmesh_uuid.empty()) {
            clear();
            return false;
        }
        TcNavMesh navmesh = TcNavMesh::from_uuid(navmesh_uuid);
        const auto* resource = navmesh.get();
        const bool same_resource = _loaded_navmesh_uuid == navmesh_uuid &&
                                   tc_navmesh_handle_eq(navmesh.handle, _loaded_navmesh_handle) &&
                                   (resource ? resource->tile_version : 0) == _loaded_tile_version;
        if (same_resource && resource && resource->is_loaded && _query_session.is_ready()) {
            if (resource->version != _loaded_version) {
                _query_session.set_asset_name(resource->name);
                _loaded_version = resource->version;
            }
            sync_query_settings();
            return true;
        }
        if (same_resource && _load_failed) {
            return false;
        }

        clear();
        _loaded_navmesh_uuid = navmesh_uuid;
        _loaded_navmesh_handle = navmesh.handle;
        _loaded_tile_version = navmesh.tile_version();

        if (!navmesh.is_valid()) {
            tc_log_warn("[DetourPathfindingWorldComponent] navmesh not found for uuid=%s", navmesh_uuid.c_str());
            _load_failed = true;
            return false;
        }
        const bool loaded = load_detour_tile_blobs_from_navmesh(navmesh, _tile_blobs);
        // Lazy loading may itself replace the resource payload and bump its version.
        _loaded_tile_version = navmesh.tile_version();
        if (!loaded) {
            _load_failed = true;
            return false;
        }

        _loaded_version = navmesh.version();
        const char* asset_name = navmesh.name();
        if (_tile_blobs.size() != 1) {
            tc_log_warn("[DetourPathfindingWorldComponent] multi-tile Detour assets are not supported yet: %s",
                        asset_name);
            _load_failed = true;
            return false;
        }

        sync_query_settings();
        if (!_query_session.load_single_tile_data(_tile_blobs[0], asset_name)) {
            _load_failed = true;
            return false;
        }

        tc_log_info("[DetourPathfindingWorldComponent] loaded '%s'", asset_name);
        return true;
    }

    DetourClosestPointResult DetourPathfindingWorldComponent::closest_point(const Vec3f& point) {
        if (!ensure_query_loaded()) {
            return {};
        }
        sync_query_settings();
        return _query_session.closest_point(point);
    }

    DetourClosestPointResult DetourPathfindingWorldComponent::closest_point_world(const Pose3& bake_frame,
                                                                                  const Vec3f& point) {
        if (!ensure_query_loaded()) {
            return {};
        }
        sync_query_settings();
        return _query_session.closest_point_world(bake_frame, point);
    }

    std::vector<Vec3f> DetourPathfindingWorldComponent::find_path(const Vec3f& start, const Vec3f& end) {
        if (!ensure_query_loaded()) {
            return {};
        }
        sync_query_settings();
        return _query_session.find_path(start, end);
    }

    std::vector<Vec3f>
    DetourPathfindingWorldComponent::find_path_world(const Pose3& bake_frame, const Vec3f& start, const Vec3f& end) {
        if (!ensure_query_loaded()) {
            return {};
        }
        sync_query_settings();
        return _query_session.find_path_world(bake_frame, start, end);
    }

    DetourPathResult DetourPathfindingWorldComponent::find_detailed_path(const Vec3f& start, const Vec3f& end) {
        if (!ensure_query_loaded()) {
            tc_log_warn("[DetourPathfindingWorldComponent] path query failed: navmesh is not ready "
                        "uuid=%s loaded_uuid=%s",
                        navmesh_uuid.c_str(),
                        _loaded_navmesh_uuid.c_str());
            return {};
        }
        sync_query_settings();
        return _query_session.find_detailed_path(start, end);
    }

    DetourPathResult DetourPathfindingWorldComponent::find_detailed_path_world(const Pose3& bake_frame,
                                                                               const Vec3f& start,
                                                                               const Vec3f& end) {
        if (!ensure_query_loaded()) {
            tc_log_warn("[DetourPathfindingWorldComponent] world-space path query failed: navmesh is not ready "
                        "uuid=%s loaded_uuid=%s",
                        navmesh_uuid.c_str(),
                        _loaded_navmesh_uuid.c_str());
            return {};
        }
        sync_query_settings();
        return _query_session.find_detailed_path_world(bake_frame, start, end);
    }

    DetourRaycastResult DetourPathfindingWorldComponent::raycast(const Vec3f& start, const Vec3f& end) {
        if (!ensure_query_loaded()) {
            return {};
        }
        sync_query_settings();
        return _query_session.raycast(start, end);
    }

    DetourRaycastResult
    DetourPathfindingWorldComponent::raycast_world(const Pose3& bake_frame, const Vec3f& start, const Vec3f& end) {
        if (!ensure_query_loaded()) {
            return {};
        }
        sync_query_settings();
        return _query_session.raycast_world(bake_frame, start, end);
    }

    namespace {

        void register_detour_pathfinding_world_inspect_fields(tc::InspectFacetBuilder& inspect) {
            inspect.add_with_accessors<DetourPathfindingWorldComponent, TcNavMesh>(
                "DetourPathfindingWorldComponent",
                "navmesh",
                "NavMesh",
                "navmesh_handle",
                [](DetourPathfindingWorldComponent* self) { return TcNavMesh::from_uuid(self->navmesh_uuid); },
                [](DetourPathfindingWorldComponent* self, TcNavMesh value) {
                    const char* uuid = value.uuid();
                    std::string next_uuid = uuid ? uuid : "";
                    if (self->navmesh_uuid != next_uuid) {
                        self->navmesh_uuid = std::move(next_uuid);
                        self->clear();
                    }
                });
            inspect.add_with_accessors<DetourPathfindingWorldComponent, float>(
                "DetourPathfindingWorldComponent",
                "query_extent_x",
                "Query Extent X",
                "float",
                [](DetourPathfindingWorldComponent* self) { return self->query_extents.x; },
                [](DetourPathfindingWorldComponent* self, float value) { self->query_extents.x = value; });
            inspect.add_with_accessors<DetourPathfindingWorldComponent, float>(
                "DetourPathfindingWorldComponent",
                "query_extent_y",
                "Query Extent Y",
                "float",
                [](DetourPathfindingWorldComponent* self) { return self->query_extents.y; },
                [](DetourPathfindingWorldComponent* self, float value) { self->query_extents.y = value; });
            inspect.add_with_accessors<DetourPathfindingWorldComponent, float>(
                "DetourPathfindingWorldComponent",
                "query_extent_z",
                "Query Extent Z",
                "float",
                [](DetourPathfindingWorldComponent* self) { return self->query_extents.z; },
                [](DetourPathfindingWorldComponent* self, float value) { self->query_extents.z = value; });
            tc::stage_inspect_field(inspect,
                                    &DetourPathfindingWorldComponent::max_polys,
                                    "DetourPathfindingWorldComponent",
                                    "max_polys",
                                    "Max Polys",
                                    "int");
        }

    } // namespace

    void DetourPathfindingWorldComponent::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<DetourPathfindingWorldComponent>(
            "DetourPathfindingWorldComponent", "termin-navmesh", "Component");
        descriptor.category("Navigation");
        register_detour_pathfinding_world_inspect_fields(descriptor.inspect());
        (void)descriptor.commit();
    }

} // namespace termin

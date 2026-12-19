#include <DetourAlloc.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <tcbase/tc_resource.h>
#include <termin/navmesh/detour_pathfinding_world_component.hpp>
#include <termin/navmesh/tc_navmesh_registry.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

namespace {
    using namespace termin;

    void require(bool condition, const char* message) {
        if (!condition) {
            std::fprintf(stderr, "%s\n", message);
            std::abort();
        }
    }

    void require_point(Vec3f point, Vec3f expected, const char* message) {
        if ((point - expected).norm() > 0.001f) {
            std::fprintf(stderr,
                         "%s: actual=(%f,%f,%f) expected=(%f,%f,%f)\n",
                         message,
                         point.x,
                         point.y,
                         point.z,
                         expected.x,
                         expected.y,
                         expected.z);
            std::abort();
        }
    }

    std::vector<unsigned char> make_tile(float elevation = 0) {
        const unsigned short vertices[] = {0, 0, 0, 10, 0, 0, 10, 0, 10, 0, 0, 10};
        const unsigned short polygons[] = {0, 1, 2, 3, 0xffff, 0xffff, 0xffff, 0xffff};
        const unsigned short flags[] = {5};
        const unsigned char areas[] = {2};
        // The detail surface has an interior raised vertex absent from the coarse polygon.
        const unsigned int detail_meshes[] = {0, 5, 0, 4};
        const float detail_vertices[] = {
            0,
            elevation,
            0,
            10,
            elevation,
            0,
            10,
            elevation,
            10,
            0,
            elevation,
            10,
            5,
            elevation + 0.25f,
            5,
        };
        const unsigned char detail_triangles[] = {0, 1, 4, 1, 1, 2, 4, 1, 2, 3, 4, 1, 3, 0, 4, 1};
        const float linear_vertices[] = {
            12,
            elevation,
            5,
            15,
            elevation,
            5,
            16,
            elevation,
            5,
            20,
            elevation,
            5,
        };
        const unsigned short linear_flags[] = {1, 1};
        const unsigned char linear_areas[] = {7, 8};
        const unsigned int linear_ids[] = {1001, 1002};
        // Deliberately one-way and attached inside both segments, at distinct positions.
        const dtLinearLink linear_links[] = {{1, 2, 32768, 49152, 0, {0, 0, 0}}};
        const float offmesh_vertices[] = {10, elevation, 5, 12, elevation, 5};
        const float offmesh_radii[] = {0.75f};
        const unsigned short offmesh_flags[] = {1};
        const unsigned char offmesh_areas[] = {3};
        const unsigned char offmesh_directions[] = {DT_OFFMESH_CON_BIDIR};
        const unsigned int offmesh_ids[] = {2001};
        dtNavMeshCreateParams params{};
        params.verts = vertices;
        params.vertCount = 4;
        params.polys = polygons;
        params.polyFlags = flags;
        params.polyAreas = areas;
        params.polyCount = 1;
        params.nvp = 4;
        params.detailMeshes = detail_meshes;
        params.detailVerts = detail_vertices;
        params.detailVertsCount = 5;
        params.detailTris = detail_triangles;
        params.detailTriCount = 4;
        params.linearSegmentVerts = linear_vertices;
        params.linearSegmentFlags = linear_flags;
        params.linearSegmentAreas = linear_areas;
        params.linearSegmentUserID = linear_ids;
        params.linearSegmentCount = 2;
        params.linearLinks = linear_links;
        params.linearLinkCount = 1;
        params.offMeshConVerts = offmesh_vertices;
        params.offMeshConRad = offmesh_radii;
        params.offMeshConFlags = offmesh_flags;
        params.offMeshConAreas = offmesh_areas;
        params.offMeshConDir = offmesh_directions;
        params.offMeshConUserID = offmesh_ids;
        params.offMeshConCount = 1;
        params.bmin[1] = elevation;
        params.bmax[0] = 21;
        params.bmax[1] = elevation + 1;
        params.bmax[2] = 10;
        params.cs = params.ch = 1;
        params.walkableHeight = 2;
        params.walkableRadius = 0.5f;
        params.walkableClimb = 1;
        params.buildBvTree = true;
        unsigned char* data = nullptr;
        int size = 0;
        require(dtCreateNavMeshData(&params, &data, &size), "snapshot fixture creation failed");
        std::vector<unsigned char> result(data, data + size);
        dtFree(data);
        return result;
    }

    const DetourSurfacePolygon& polygon(const DetourSurfaceSnapshot& mesh, unsigned int user_id) {
        for (const auto& poly : mesh.polygons) {
            if (poly.user_id == user_id)
                return poly;
        }
        require(false, "expected snapshot polygon missing");
        std::abort();
    }

    const DetourSurfaceLink& link(const DetourSurfacePolygon& from, unsigned long long to) {
        for (const auto& portal : from.links) {
            if (portal.poly_ref == to)
                return portal;
        }
        require(false, "expected directed snapshot link missing");
        std::abort();
    }

    void test_snapshot() {
        DetourQuerySession query;
        const auto initial = query.generation();
        require(query.surface_snapshot().polygons.empty(), "new session snapshot must be empty");
        const auto data = make_tile();
        require(query.load_single_tile_data(data, "snapshot-test"), "snapshot tile load failed");
        require(query.generation() > initial, "load must advance geometry generation");
        const auto& mesh = query.surface_snapshot();
        require(std::fabs(mesh.walkable_climb - 1) < 0.001f, "snapshot must retain native walkable climb");
        require(mesh.polygons.size() == 4, "snapshot omitted polygons");
        std::set<unsigned long long> refs;
        for (const auto& poly : mesh.polygons) {
            require(poly.poly_ref != 0 && refs.insert(poly.poly_ref).second, "polygon refs must be nonzero and unique");
        }
        const auto& ground = polygon(mesh, 0);
        require(ground.poly_type == DT_POLYTYPE_GROUND && ground.area == 2 && ground.flags == 5,
                "ground metadata was lost");
        require(ground.vertices.size() == 4 && ground.detail_triangles.size() == 4,
                "detail surface must retain all triangles");
        require_point(ground.vertices[2], {10, 10, 0}, "coarse vertices must use Termin coordinates");
        for (const auto& triangle : ground.detail_triangles) {
            require_point(triangle[2], {5, 5, 0.25f}, "interior detail height was lost");
        }
        const auto closest = query.closest_point({5, 5, 0.3f});
        require(closest.success && closest.poly_ref == ground.poly_ref, "snapshot refs must match query refs");
        const auto& first = polygon(mesh, 1001);
        const auto& second = polygon(mesh, 1002);
        const auto& offmesh = polygon(mesh, 2001);
        require(first.poly_type == DT_POLYTYPE_LINEAR && first.area == 7 && first.flags == 1,
                "linear metadata was lost");
        require(second.poly_type == DT_POLYTYPE_LINEAR && second.area == 8, "second linear metadata was lost");
        require(offmesh.poly_type == DT_POLYTYPE_OFFMESH_CONNECTION && offmesh.area == 3, "offmesh metadata was lost");
        require(first.detail_triangles.empty() && offmesh.detail_triangles.empty(),
                "typed polygons must not invent triangle surfaces");
        const auto& directed = link(first, second.poly_ref);
        require_point(
            directed.left, {12 + 3 * (127 / 255.0f), 5, 0}, "linear source attachment must retain interior t");
        require_point(
            directed.target_left, {16 + 4 * (191 / 255.0f), 5, 0}, "linear target attachment must retain interior t");
        require_point(directed.right, directed.left, "linear source portal must be a point");
        require_point(directed.target_right, directed.target_left, "linear target portal must be a point");
        require(second.links.empty(), "one-way linear link must not invent reverse adjacency");
        require_point(link(ground, offmesh.poly_ref).left, {10, 5, 0}, "ground offmesh attachment is wrong");
        require_point(link(offmesh, ground.poly_ref).left, {10, 5, 0}, "offmesh return attachment is wrong");
        require_point(link(offmesh, first.poly_ref).left, {12, 5, 0}, "offmesh exit attachment is wrong");
        require_point(link(first, offmesh.poly_ref).left, {12, 5, 0}, "linear offmesh attachment is wrong");
        const auto loaded = query.generation();
        query.clear();
        require(query.generation() > loaded && query.surface_snapshot().polygons.empty(),
                "clear must invalidate snapshot and generation");
        const auto cleared = query.generation();
        require(query.load_single_tile_data(data), "reload failed");
        require(query.generation() > cleared, "reload must advance generation even for identical bytes");
    }

    void set_resource(tc_navmesh_handle handle, std::vector<unsigned char>& data) {
        tc_navmesh_tile tile{};
        tile.data = data.data();
        tile.data_size = data.size();
        require(tc_navmesh_set_tiles(tc_navmesh_get(handle), &tile, 1), "resource tile update failed");
    }

    void test_resource_metadata() {
        tc_navmesh_init();
        {
            DetourPathfindingWorldComponent component;
            component.navmesh_uuid = "surface-snapshot-metadata-test";
            const auto handle = tc_navmesh_declare(component.navmesh_uuid.c_str(), "Floor");
            auto data = make_tile();
            set_resource(handle, data);
            auto* resource = tc_navmesh_get(handle);
            require(tc_navmesh_set_metadata(resource, "Floor", "Human", "z_up"), "metadata setup failed");
            require(component.rebuild(), "cannot load metadata fixture");
            const auto graph = component.surface_graph();
            const auto generation = component.generation();
            const auto tile_version = resource->tile_version;
            const auto original = component.closest_point({5, 5, 0.3f});
            require(graph && original.success, "metadata fixture must be queryable");

            auto change = [&](const char* name, const char* agent, const char* system, bool changed) {
                const auto version = resource->version;
                require(tc_navmesh_set_metadata(resource, name, agent, system), "metadata update failed");
                require(resource->version == version + (changed ? 1u : 0u), "incorrect resource version");
                require(resource->tile_version == tile_version, "metadata changed tile version");
                require(component.is_ready(), "metadata invalidated Detour readiness");
                const auto point = component.closest_point({5, 5, 0.3f});
                require(point.success && point.poly_ref == original.poly_ref, "metadata changed closest polygon");
                require_point(point.point, original.point, "metadata moved closest point");
                require(component.surface_graph() == graph, "metadata replaced the resource graph");
                require(component.generation() == generation, "metadata caused a tile reload");
            };
            change("Floor", "Human", "z_up", false);
            change("Renamed", "Human", "z_up", true);
            require(tc_navmesh_handle_eq(handle, tc_navmesh_find_by_name("Renamed")), "new name was not published");
            require(tc_navmesh_handle_is_invalid(tc_navmesh_find_by_name("Floor")), "old name still resolves");
            change(nullptr, "Robot", "z_up", true);
            require(std::string(resource->agent_type) == "Robot", "agent change was not published");
            change("", "Robot", "recast_y_up", true);
            require(std::string(resource->coordinate_system) == "recast_y_up", "coordinate change was not published");
            change(nullptr, nullptr, "", true);
            require(!resource->agent_type && !resource->coordinate_system, "empty fields must clear both labels");
            change("Renamed", "", nullptr, false);

            tc_navmesh_clear_tiles(resource);
            require(resource->tile_version != tile_version && !component.is_ready(), "clear kept stale tile data");
            require(!component.surface_graph(), "clear kept stale graph");
            set_resource(handle, data);
            require(component.closest_point({5, 5, 0.3f}).success, "restoring a tile must retry failed queries");
            require(component.surface_graph() != graph, "restoring a tile kept the old graph");
        }
        tc_navmesh_shutdown();
    }

    void test_resource_reload() {
        tc_navmesh_init();
        {
            DetourPathfindingWorldComponent component;
            component.navmesh_uuid = "surface-snapshot-reload-test";
            require(component.surface_snapshot() == nullptr, "missing resource must fail to load");
            auto handle = tc_navmesh_create(component.navmesh_uuid.c_str());
            auto data = make_tile();
            set_resource(handle, data);
            const auto* mesh = component.surface_snapshot();
            require(mesh != nullptr && component.is_ready(), "resource creation must recover failed-load cache");
            require_point(polygon(*mesh, 0).vertices[0], {0, 0, 0}, "initial resource geometry wrong");
            const auto initial_graph = component.surface_graph();
            require(initial_graph && component.rebuild() && initial_graph == component.surface_graph(),
                    "raw tile graph must survive a session rebuild");
            const auto generation = component.generation();
            data = make_tile(2);
            set_resource(handle, data);
            require(!component.is_ready(), "same UUID with changed payload must invalidate readiness");
            mesh = component.surface_snapshot();
            require(mesh != nullptr && mesh->generation > generation, "resource update must refresh snapshot");
            require_point(polygon(*mesh, 0).vertices[0], {0, 0, 2}, "same UUID reload kept stale geometry");
            const auto updated_graph = component.surface_graph();
            require(updated_graph && updated_graph != initial_graph, "replacement raw tile must invalidate old graph");
            const auto updated = mesh->generation;
            const auto updated_version = tc_navmesh_get(handle)->version;
            const auto updated_tile_version = tc_navmesh_get(handle)->tile_version;
            require(component.surface_snapshot()->generation == updated, "unchanged resource must retain generation");

            // Recycle the registry slot with the same UUID and same loaded version.
            require(tc_navmesh_destroy(handle), "resource destroy failed");
            const auto replacement = tc_navmesh_create(component.navmesh_uuid.c_str());
            require(!tc_navmesh_handle_eq(handle, replacement), "recreated resource must get new handle generation");
            data = make_tile(4);
            set_resource(replacement, data);
            set_resource(replacement, data);
            require(tc_navmesh_get(replacement)->version == updated_version, "replacement fixture version changed");
            require(tc_navmesh_get(replacement)->tile_version == updated_tile_version,
                    "replacement fixture tile version changed");
            require(!component.is_ready(), "replacement handle must invalidate readiness");
            mesh = component.surface_snapshot();
            require(mesh != nullptr && mesh->generation > updated, "handle replacement must refresh snapshot");
            require_point(polygon(*mesh, 0).vertices[0], {0, 0, 4}, "replacement resource kept stale geometry");
            require(component.surface_graph() != updated_graph, "recycled handle kept the old graph");
            require(tc_navmesh_destroy(replacement), "replacement destroy failed");
            require(component.surface_snapshot() == nullptr, "destroyed resource must not expose old snapshot");
        }
        tc_navmesh_shutdown();
    }

    struct NavMeshLoadProbe {
        tc_navmesh_handle original;
        tc_navmesh_handle replacement = tc_navmesh_handle_invalid();
        bool replace = false;
        bool success = false;
    };

    bool replace_navmesh_during_load(const char* uuid, void* user_data) {
        auto& probe = *static_cast<NavMeshLoadProbe*>(user_data);
        const std::string expected(uuid);
        require(tc_navmesh_destroy(probe.original), "loader must destroy original navmesh");
        if (probe.replace)
            probe.replacement = tc_navmesh_declare(expected.c_str(), "replacement");
        require(expected == uuid, "loader UUID must survive destroying the original resource");
        return probe.success;
    }

    void test_dedicated_loader_replacement() {
        tc_navmesh_init();
        NavMeshLoadProbe probe;
        probe.replace = true;
        probe.success = true;
        probe.original = tc_navmesh_declare_with_loader(
            "navmesh-loader-identity", "deferred", replace_navmesh_during_load, &probe);
        require(!tc_navmesh_ensure_loaded(probe.original), "replacement cannot satisfy the original load");
        require(tc_navmesh_is_valid(probe.replacement), "dedicated loader must create a replacement");
        require(!tc_navmesh_is_loaded(probe.replacement), "new generation must remain unloaded");
        bool source_called = false;
        tc_resource_set_loader([](const char*, void* user) {
            *static_cast<bool*>(user) = true;
            return true;
        }, &source_called);
        require(tc_navmesh_ensure_loaded(probe.replacement), "cannot load replacement");
        tc_resource_clear_loader();
        require(source_called, "recycled navmesh slot retained its old callback");
        tc_navmesh_shutdown();
    }

    void test_lazy_load_identity() {
        for (const bool replace : {false, true}) {
            for (const bool success : {false, true}) {
                tc_navmesh_init();
                NavMeshLoadProbe probe;
                probe.original = tc_navmesh_declare("navmesh-loader-identity", "deferred");
                probe.replace = replace;
                probe.success = success;
                tc_resource_set_loader(replace_navmesh_during_load, &probe);
                const bool loaded = tc_navmesh_ensure_loaded(probe.original);
                tc_resource_clear_loader();
                require(!loaded, "loader must reject a destroyed/replaced navmesh even after successful callback");
                require(!tc_navmesh_is_valid(probe.original), "original handle must remain invalid");
                if (replace) {
                    require(probe.replacement.index == probe.original.index, "replacement must recycle the pool slot");
                    require(tc_navmesh_is_valid(probe.replacement), "replacement must remain valid");
                    require(!tc_navmesh_is_loaded(probe.replacement), "loader must not mark the replacement loaded");
                }
                tc_navmesh_shutdown();
            }
        }
    }
} // namespace

int main() {
    test_snapshot();
    test_resource_metadata();
    test_resource_reload();
    test_lazy_load_identity();
    test_dedicated_loader_replacement();
    return 0;
}

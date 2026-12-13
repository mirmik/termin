#include <tcbase/tc_log.h>
#include <termin/collision/collision.hpp>
#include <termin/navmesh/detour_navmesh_build.hpp>
#include <termin/navmesh/detour_query_session.hpp>

#include <DetourCommon.h>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

using namespace termin;

struct Floor {
    std::vector<float> positions;
    std::vector<int> triangles;
    std::vector<std::unique_ptr<colliders::BoxCollider>> boxes;
    collision::CollisionWorld world;

    void add(float x0, float y0, float x1, float y1) {
        // Recast has Y up. Only the upper face supplies walkable triangles.
        const int i = int(positions.size() / 3);
        positions.insert(positions.end(), {x0, 0, y0, x1, 0, y0, x1, 0, y1, x0, 0, y1});
        triangles.insert(triangles.end(), {i, i+2, i+1, i, i+3, i+2});

        // In the collision world Z is up. The top of each box is at Z = 0.
        const GeneralPose3 pose(Quat::identity(), Vec3((x1+x0)/2, (y1+y0)/2, -0.1));
        boxes.push_back(std::make_unique<colliders::BoxCollider>(
            Vec3((x1-x0)/2, (y1-y0)/2, 0.1), pose));
        world.add(boxes.back().get());
    }
};

struct MeshOwner {
    RecastBuildResult result;
    explicit MeshOwner(RecastBuildResult mesh) : result(mesh) {}
    MeshOwner(const MeshOwner&) = delete;
    MeshOwner& operator=(const MeshOwner&) = delete;
    ~MeshOwner() { free_recast_build_result(result); }
};

void load(DetourQuerySession& query, const Floor& floor, int cell_mm) {
    RecastNavMeshBuildConfig settings;
    settings.cell_size = cell_mm / 1000.0f;
    settings.cell_height = 0.1f;
    settings.agent_height = 1.8f;
    settings.agent_radius = 0.3f;
    settings.agent_max_climb = 0.2f;
    settings.min_region_area = 0;
    settings.merge_region_area = 0;
    settings.build_detail_mesh = true;

    MeshOwner mesh(build_recast_navmesh(floor.positions.data(), int(floor.positions.size()/3),
                                        floor.triangles.data(), int(floor.triangles.size()/3), settings));
    if (!mesh.result.success) throw std::runtime_error(mesh.result.error);

    DetourNavMeshBuildConfig params;
    params.agent_height = settings.agent_height;
    params.agent_radius = settings.agent_radius;
    params.agent_max_climb = settings.agent_max_climb;
    const auto tile = build_detour_navmesh_tile_data(mesh.result, params);
    if (!tile.success) throw std::runtime_error(tile.error);
    if (!query.load_single_tile_data(tile.data, "Quay"))
        throw std::runtime_error("Cannot load the tile");
}

// Recompute the two upper bounds from Detour's half-plane test.
// The values are for the unshifted segment on this one horizontal tile.
void print_corner(const DetourQuerySession& query, unsigned long long start_poly) {
    const float start[] = {-4, 0.1f, 0};
    const float end[] = {4, 0, 0};
    for (const auto& poly : query.surface_snapshot().polygons) {
        if (poly.poly_ref != start_poly) continue;
        std::vector<float> verts;
        for (auto v : poly.vertices) verts.insert(verts.end(), {v.x, v.z, v.y});
        const int n = int(poly.vertices.size());
        int entry = -1, exit = -1;
        float t0 = 0, t1 = 0;
        if (!dtIntersectSegmentPoly2D(start, end, verts.data(), n, t0, t1, entry, exit))
            throw std::runtime_error("Segment missed the starting polygon");
        std::cout << std::setprecision(10) << "polygon " << start_poly << ", exit " << exit << '\n';
        for (int j = 0; j < n; ++j) {
            float dir[3], side[3], diff[3];
            const float* p = &verts[3*j];
            dtVsub(dir, end, start);
            dtVsub(side, &verts[3*((j+1)%n)], p);
            dtVsub(diff, start, p);
            const float d = dtVperp2D(dir, side);
            if (d <= 0) continue;
            const float t = dtVperp2D(side, diff) / d;
            std::cout << "edge " << j << ", t=" << t << '\n';
        }
    }
}

void point(std::ostream& out, Vec3f p) {
    out << '[' << p.x << ',' << p.y << ',' << p.z << ']';
}

void observe(std::ostream& out, Floor& floor, DetourQuerySession& query, int offset_mm, bool explain) {
    const float y = offset_mm / 1000.0f;
    const Vec3f a{-4, y, 0}, b{4, y, 0};
    const auto floor_hit = floor.world.raycast_closest(Ray3(Vec3(0, y, 1), Vec3(0, 0, -1)));
    const auto path = query.find_detailed_path(a, b);
    const auto ray = query.raycast(a, b);
    if (!ray.success || !path.success || path.points.empty())
        throw std::runtime_error("Cannot read navigation result");

    if (explain && !ray.visited.empty()) print_corner(query, ray.visited.front());
    out << "{\"offset\":" << offset_mm << ",\"floor\":";
    if (floor_hit.hit()) out << floor_hit.distance;
    else out << "null";
    out << ",\"partial\":" << path.partial << ",\"path\":[";
    bool first = true;
    for (const auto& step : path.points) {
        if (!first) out << ',';
        first = false;
        point(out, step.point);
    }
    out << "],\"hit\":" << ray.hit << ",\"stop\":";
    point(out, ray.hit_position);
    out << ",\"visited\":[";
    for (size_t i = 0; i < ray.visited.size(); ++i)
        out << (i ? "," : "") << ray.visited[i];
    out << "]}";
}

void sample(std::ostream& out, int width_mm, int cell_mm) {
    Floor floor;
    floor.add(-6, -3, -1, 3);
    floor.add(1, -3, 6, 3);
    const float half = width_mm / 2000.0f;
    if (half > 0) floor.add(-1, -half, 1, half);

    DetourQuerySession query;
    load(query, floor, cell_mm);
    out << "{\"width\":" << width_mm << ",\"cell\":" << cell_mm << ",\"polygons\":[";
    bool first = true;
    for (const auto& poly : query.surface_snapshot().polygons) {
        if (!first) out << ',';
        first = false;
        out << "{\"id\":" << poly.poly_ref << ",\"v\":[";
        for (size_t i = 0; i < poly.vertices.size(); ++i) {
            if (i) out << ',';
            point(out, poly.vertices[i]);
        }
        out << "],\"edges\":[";
        for (size_t i = 0; i < poly.links.size(); ++i) {
            if (i) out << ',';
            out << int(poly.links[i].edge);
        }
        out << "]}";
    }
    out << "],\"runs\":[";
    for (int offset : {-1, 0, 1}) {
        if (offset > -1) out << ',';
        observe(out, floor, query, offset, width_mm == 800 && cell_mm == 100 && offset == 0);
    }
    out << "]}";
}

int main() try {
    tc_log_set_level(TC_LOG_WARN);
    std::ofstream out("gangway-data.js");
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << std::setprecision(9) << std::boolalpha;
    out << "// Generated by gangway.cpp\nconst terminGangway = [\n";
    int count = 0;
    for (int cell : {50, 100, 200}) {
        for (int width : {0, 600, 700, 750, 799, 800, 801, 850, 1000, 1200, 1250, 1300}) {
            if (count++) out << ",\n";
            sample(out, width, cell);
        }
    }
    out << "\n];\n";
    out.close();
    std::cout << count << " tiles, " << 3 * count << " sets of queries\n";
} catch (const std::exception& e) {
    std::cerr << "Gangway: " << e.what() << '\n';
    return 1;
}

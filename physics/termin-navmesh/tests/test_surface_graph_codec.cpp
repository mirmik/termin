#include <termin/navmesh/surface_graph_codec.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>

namespace {
    using namespace termin;
    void require(bool condition, const char* message) {
        if (!condition) {
            std::fprintf(stderr, "surface graph codec: %s\n", message);
            std::abort();
        }
    }

    template <class Operation> void rejected(Operation operation, const char* message) {
        try {
            operation();
        } catch (const std::runtime_error&) {
            return;
        }
        require(false, message);
    }
} // namespace

int main() {
    using namespace termin;
    const std::vector<unsigned char> tile{17, 0, 3, 5};
    const uint64_t ref = (1ull << 40) + 10;
    DetourSurfaceSnapshot mesh;
    mesh.generation = 55;
    mesh.polygons.resize(3);
    for (size_t i = 0; i < mesh.polygons.size(); ++i) {
        auto& polygon = mesh.polygons[i];
        polygon.flags = 1;
        polygon.poly_ref = ref + i;
        polygon.area = 1 + i;
    }
    mesh.polygons[0].links = {{ref + 1}, {ref + 2}};
    mesh.polygons[2].poly_type = 1;
    mesh.polygons[2].user_id = 123;

    // Include a point transition, reverse-sorted destination IDs and a clipped
    // interval whose double-precision coordinates must survive serialization.
    const Vec3 a{0, -0.0, 0}, b{1, 0, 0}, c{0, 1, 0}, d{1, 1, 0};
    const Vec3 p{1.0 / 3, 2.0 / 3, 0};
    BakedSurfaceGraph baked;
    auto& graph = baked.graph;
    graph.faces = {
        {7, 9, ref, 0, 1, 0, {a, b, c}}, {7, 9, ref + 1, 0, 2, 0, {b, d, c}}, {7, 9, ref + 2, 1, 3, 123, {a, d}}};
    graph.portals = {{0, 2, a, a}, {0, 1, b, p}};
    graph.index();
    baked.boundaries = {{0, p, c}, {1, d, c}};
    baked.neighbors = {{ref, ref + 1}};

    auto encoded = encode_surface_graph(baked, tile);
    const auto decoded = decode_surface_graph(encoded, tile, mesh);
    const auto& restored = decoded.graph;
    require(restored.faces.size() == 3 && restored.portals.size() == 2, "record counts changed");
    require(restored.faces[0].surface == 0 && restored.faces[0].generation == 0, "persisted a runtime identity");
    require(restored.faces[2].poly_ref == ref + 2 && restored.faces[2].poly_type == 1 && restored.faces[2].area == 3 &&
                restored.faces[2].user_id == 123,
            "lost transition metadata");
    require(restored.outgoing == graph.outgoing && restored.portals[0].to == 2 && restored.portals[1].to == 1,
            "changed directed portal order");
    require(restored.portals[1].b.x == p.x && std::signbit(restored.faces[0].vertices[0].y), "lossy geometry");
    require(decoded.boundaries.size() == 2 && decoded.boundaries[0].a.y == p.y && decoded.neighbors == baked.neighbors,
            "lost seam inputs");
    require(encode_surface_graph(decoded, tile) == encoded, "non-deterministic round trip");

    auto other_tile = tile;
    other_tile[1] = 9;
    rejected([&] { decode_surface_graph(encoded, other_tile, mesh); }, "accepted stale tile");
    rejected([&] { decode_surface_graph(std::span(encoded).first(15), tile, mesh); }, "accepted short header");
    auto damaged = encoded;
    damaged[damaged.size() / 2] ^= 0x80;
    rejected([&] { decode_surface_graph(damaged, tile, mesh); }, "accepted damaged graph");

    // Re-encode malformed input so that record validation runs after checksum verification.
    auto roundtrip = [&](const BakedSurfaceGraph& input) {
        decode_surface_graph(encode_surface_graph(input, tile), tile, mesh);
    };
    auto invalid = baked;
    invalid.graph.faces[0].poly_ref = 17;
    rejected([&] { roundtrip(invalid); }, "accepted unknown polygon");
    invalid = baked;
    invalid.graph.portals[0].from = 3;
    rejected([&] { roundtrip(invalid); }, "accepted portal index past end");
    invalid = baked;
    std::swap(invalid.graph.portals[1].to, invalid.graph.portals[1].from);
    rejected([&] { roundtrip(invalid); }, "accepted reversed one-way portal");
    invalid = baked;
    invalid.boundaries[0].face = 2;
    rejected([&] { roundtrip(invalid); }, "accepted seam on point transition");
    invalid = baked;
    invalid.neighbors.push_back(invalid.neighbors[0]);
    rejected([&] { roundtrip(invalid); }, "accepted duplicate adjacency");
    invalid = baked;
    invalid.graph.faces[0].vertices[0].x = std::numeric_limits<double>::quiet_NaN();
    rejected([&] { roundtrip(invalid); }, "accepted non-finite vertex");
    return 0;
}

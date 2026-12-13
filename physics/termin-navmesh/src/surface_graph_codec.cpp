#include <termin/navmesh/surface_graph_codec.hpp>

#include <DetourNavMesh.h>
#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <map>
#include <stdexcept>
#include <termin/navmesh/detour_query_session.hpp>
#include <unordered_map>

namespace termin {
    namespace {
        // TSG1, little endian. The payload contains five counts, a shared table of
        // exact binary64 points, then faces, portals, boundaries and directed
        // polygon adjacency. Face attributes belong to the referenced Detour
        // polygon. Runtime identities and the derived outgoing index are omitted.
        constexpr uint32_t magic = 0x31475354;

        void check(bool valid, const char* message) {
            if (!valid)
                throw std::runtime_error(std::string("Invalid baked surface graph: ") + message);
        }

        uint64_t checksum(std::span<const unsigned char> bytes) {
            uint64_t hash = 14695981039346656037ull;
            for (auto byte : bytes)
                hash = (hash ^ byte) * 1099511628211ull;
            return hash;
        }

        struct Writer {
            std::vector<unsigned char> bytes;
            void u32(size_t n) {
                check(n <= UINT32_MAX, "index or count exceeds 32 bits");
                for (int i = 0; i < 4; ++i)
                    bytes.push_back(static_cast<unsigned char>(n >> (8 * i)));
            }
            void u64(uint64_t n) {
                u32(n & UINT32_MAX);
                u32(n >> 32);
            }
        };

        struct Reader {
            std::span<const unsigned char> bytes;
            uint32_t u32() {
                check(bytes.size() >= 4, "truncated record");
                uint32_t n = 0;
                for (int i = 0; i < 4; ++i)
                    n |= uint32_t(bytes[i]) << (8 * i);
                bytes = bytes.subspan(4);
                return n;
            }
            uint64_t u64() {
                const uint64_t lo = u32();
                return lo | (uint64_t(u32()) << 32);
            }
        };
    } // namespace

    std::vector<unsigned char> encode_surface_graph(const BakedSurfaceGraph& baked,
                                                    std::span<const unsigned char> tile) {
        const auto& graph = baked.graph;
        Writer points, records;
        // Assign IDs by first occurrence, retaining even the sign of zero.
        std::map<std::array<uint64_t, 3>, size_t> ids;
        auto point = [&](Vec3 p) {
            check(p.is_finite(), "non-finite vertex");
            const std::array bits{
                std::bit_cast<uint64_t>(p.x), std::bit_cast<uint64_t>(p.y), std::bit_cast<uint64_t>(p.z)};
            auto [it, inserted] = ids.try_emplace(bits, ids.size());
            if (inserted)
                for (auto component : bits)
                    points.u64(component);
            records.u32(it->second);
        };
        for (const auto& face : graph.faces) {
            records.u64(face.poly_ref);
            records.u32(face.vertices.size());
            for (const auto& vertex : face.vertices)
                point(vertex);
        }
        for (const auto& portal : graph.portals) {
            records.u32(portal.from);
            records.u32(portal.to);
            point(portal.a);
            point(portal.b);
        }
        for (const auto& edge : baked.boundaries) {
            records.u32(edge.face);
            point(edge.a);
            point(edge.b);
        }
        for (auto [from, to] : baked.neighbors) {
            records.u64(from);
            records.u64(to);
        }

        Writer result;
        result.bytes.reserve(40 + points.bytes.size() + records.bytes.size());
        result.u32(magic);
        result.u64(checksum(tile));
        result.u32(ids.size());
        result.u32(graph.faces.size());
        result.u32(graph.portals.size());
        result.u32(baked.boundaries.size());
        result.u32(baked.neighbors.size());
        result.bytes.insert(result.bytes.end(), points.bytes.begin(), points.bytes.end());
        result.bytes.insert(result.bytes.end(), records.bytes.begin(), records.bytes.end());
        result.u64(checksum(result.bytes));
        return std::move(result.bytes);
    }

    namespace {
        Reader checked_records(std::span<const unsigned char> data, std::span<const unsigned char> tile) {
            check(data.size() >= 40, "truncated header");
            Reader reader{data.first(data.size() - 8)};
            check(reader.u32() == magic, "unsupported format or version");
            check(reader.u64() == checksum(tile), "Detour tile checksum mismatch");
            check(Reader{data.last(8)}.u64() == checksum(data.first(data.size() - 8)), "payload checksum mismatch");

            return reader;
        }

        BakedSurfaceGraph decode_records(Reader reader, const DetourSurfaceSnapshot& mesh) {
            const auto point_count = reader.u32();
            const auto face_count = reader.u32();
            const auto portal_count = reader.u32();
            const auto edge_count = reader.u32();
            const auto neighbor_count = reader.u32();
            // Bound all allocations by the available bytes before reserving memory.
            const uint64_t minimum = 24ull * point_count + 20ull * face_count + 16ull * portal_count +
                                     12ull * edge_count + 16ull * neighbor_count;
            check(minimum <= reader.bytes.size(), "record counts exceed available data");

            std::vector<Vec3> points;
            points.reserve(point_count);
            for (size_t i = 0; i < point_count; ++i) {
                Vec3 p{std::bit_cast<double>(reader.u64()),
                       std::bit_cast<double>(reader.u64()),
                       std::bit_cast<double>(reader.u64())};
                check(p.is_finite(), "non-finite vertex");
                points.push_back(p);
            }
            auto point = [&]() {
                auto id = reader.u32();
                check(id < points.size(), "point index out of range");
                return points[id];
            };
            std::unordered_map<uint64_t, const DetourSurfacePolygon*> polygons;
            polygons.reserve(mesh.polygons.size());
            for (const auto& polygon : mesh.polygons)
                if (polygon.flags)
                    polygons.emplace(polygon.poly_ref, &polygon);
            auto polygon = [&](uint64_t ref) -> const DetourSurfacePolygon& {
                auto it = polygons.find(ref);
                check(it != polygons.end(), "missing or disabled polygon");
                return *it->second;
            };

            auto linked = [&](uint64_t from, uint64_t to) {
                const auto& links = polygon(from).links;
                return std::any_of(
                    links.begin(), links.end(), [&](const DetourSurfaceLink& l) { return l.poly_ref == to; });
            };

            BakedSurfaceGraph baked;
            auto& graph = baked.graph;
            graph.faces.reserve(face_count);
            for (size_t i = 0; i < face_count; ++i) {
                const auto& poly = polygon(reader.u64());
                const auto count = reader.u32();
                check(poly.poly_type ? count == 2 : (count == 3 || count == 4), "invalid face vertex count");
                auto& face = graph.faces.emplace_back();
                face.poly_ref = poly.poly_ref;
                face.poly_type = poly.poly_type;
                face.area = poly.area;
                face.user_id = poly.user_id;
                face.vertices.reserve(count);
                for (size_t j = 0; j < count; ++j)
                    face.vertices.push_back(point());
            }
            graph.portals.reserve(portal_count);
            for (size_t i = 0; i < portal_count; ++i) {
                const auto from = reader.u32(), to = reader.u32();
                check(from < face_count && to < face_count && from != to, "invalid portal face indices");
                const auto a = graph.faces[from].poly_ref, b = graph.faces[to].poly_ref;
                check(a == b || linked(a, b), "portal direction does not match Detour");
                graph.portals.push_back({from, to, point(), point()});
            }
            baked.boundaries.reserve(edge_count);
            for (size_t i = 0; i < edge_count; ++i) {
                const auto id = reader.u32();
                check(id < face_count && !graph.faces[id].poly_type, "invalid boundary face");
                baked.boundaries.push_back({id, point(), point()});
            }
            baked.neighbors.reserve(neighbor_count);
            for (size_t i = 0; i < neighbor_count; ++i) {
                const std::pair link{reader.u64(), reader.u64()};
                const auto& source = polygon(link.first);
                check(link.first != link.second && !source.poly_type && !polygon(link.second).poly_type &&
                          linked(link.first, link.second),
                      "invalid polygon adjacency");
                check(baked.neighbors.empty() || baked.neighbors.back() < link, "unordered or duplicate neighbors");
                baked.neighbors.push_back(link);
            }
            check(reader.bytes.empty(), "trailing data");
            graph.index();
            return baked;
        }
    } // namespace

    BakedSurfaceGraph decode_surface_graph(std::span<const unsigned char> data,
                                           std::span<const unsigned char> tile,
                                           const DetourSurfaceSnapshot& mesh) {
        return decode_records(checked_records(data, tile), mesh);
    }

    BakedSurfaceGraph decode_surface_graph(std::span<const unsigned char> data, std::span<const unsigned char> tile) {
        // Check for mismatched or damaged bytes before Detour reads the tile header.
        auto records = checked_records(data, tile);
        DetourQuerySession session;
        check(tile.size() >= sizeof(dtMeshHeader) && tile.size() <= std::numeric_limits<int>::max() &&
                  session.load_single_tile_data(tile.data(), static_cast<int>(tile.size()), "baked surface graph"),
              "invalid Detour tile");
        return decode_records(records, session.surface_snapshot());
    }
} // namespace termin

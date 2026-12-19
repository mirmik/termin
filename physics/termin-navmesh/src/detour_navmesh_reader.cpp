#include <termin/navmesh/detour_navmesh_asset_utils.hpp>

#include <DetourNavMesh.h>
#include <cstring>
#include <stdexcept>
#include <tcbase/trent/json.h>
#include <termin/navmesh/detour_query_session.hpp>
#include <termin/navmesh/surface_graph_codec.hpp>
#include <termin/navmesh/surface_graph_resource.hpp>

namespace termin {
    namespace {
        const nos::trent& field(const nos::trent& object, const char* name) {
            const auto* value = object.is_dict() ? object._get(name) : nullptr;
            if (!value)
                throw std::runtime_error(std::string("missing Detour navmesh field '") + name + "'");
            return *value;
        }

        const std::string& text(const nos::trent& object, const char* name) {
            const auto& value = field(object, name);
            if (!value.is_string() || value.as_string().find('\0') != std::string::npos)
                throw std::runtime_error(std::string("invalid Detour navmesh string '") + name + "'");
            return value.as_string();
        }

        int32_t integer(const nos::trent& object, const char* name) {
            const auto& value = field(object, name);
            if (!value.is_integer() || value.as_integer() < INT32_MIN || value.as_integer() > INT32_MAX)
                throw std::runtime_error(std::string("invalid Detour navmesh integer '") + name + "'");
            return static_cast<int32_t>(value.as_integer());
        }

        std::vector<unsigned char> decode_blob(const nos::trent& record) {
            const int size = integer(record, "data_size");
            const auto& encoded = text(record, "data");
            if (size <= 0 || text(record, "data_encoding") != "base64")
                throw std::runtime_error("expected a nonempty base64 Detour payload");
            auto bytes = base64_decode(encoded);
            if (bytes.size() != static_cast<size_t>(size) || base64_encode(bytes.data(), size) != encoded)
                throw std::runtime_error("invalid Detour base64 payload or data_size");
            return bytes;
        }

        // Detour computes pointers to the tile sections from the header counts.
        // Check the layout before giving it the bytes, including for graphless v2 files.
        void check_tile(const std::vector<unsigned char>& bytes) {
            dtMeshHeader h{};
            if (bytes.size() < sizeof(h))
                throw std::runtime_error("truncated Detour tile header");
            std::memcpy(&h, bytes.data(), sizeof(h));
            if (h.magic != DT_NAVMESH_MAGIC || h.version != DT_NAVMESH_VERSION ||
                h.polyCount <= 0 || h.vertCount <= 0 || h.maxLinkCount <= 0)
                throw std::runtime_error("invalid or incompatible Detour tile header");
            size_t remaining = bytes.size() - sizeof(h);
            auto section = [&](int count, size_t stride) {
                if (count < 0 || static_cast<size_t>(count) > remaining / stride)
                    throw std::runtime_error("truncated Detour tile section");
                remaining -= static_cast<size_t>(count) * stride;
            };
            section(h.vertCount, 3 * sizeof(float));
            section(h.polyCount, sizeof(dtPoly));
            section(h.maxLinkCount, sizeof(dtLink));
            section(h.detailMeshCount, sizeof(dtPolyDetail));
            section(h.detailVertCount, 3 * sizeof(float));
            section(h.detailTriCount, 4);
            section(h.bvNodeCount, sizeof(dtBVNode));
            section(h.linearSegmentCount, sizeof(dtLinearSegment));
            section(h.linearLinkCount, sizeof(dtLinearLink));
            section(h.offMeshConCount, sizeof(dtOffMeshConnection));
            if (remaining)
                throw std::runtime_error("unexpected trailing data in Detour tile");
        }
    } // namespace

    void read_detour_navmesh(const std::string& content, tc_navmesh* destination) {
        const auto document = nos::json::parse(content);
        const auto version = integer(document, "version");
        if (text(document, "format") != "termin.detour_navmesh" || (version != 2 && version != 3))
            throw std::runtime_error("expected termin.detour_navmesh version 2 or 3");
        const auto& name = text(document, "name");
        const auto& agent = text(document, "agent_type");
        const auto& coordinates = text(document, "coordinate_system");
        if (coordinates != "recast_y_up")
            throw std::runtime_error("expected recast_y_up Detour coordinates");
        const auto& tiles = field(document, "tiles");
        if (!tiles.is_list() || tiles.as_list().size() != 1)
            throw std::runtime_error("expected exactly one Detour tile");
        const auto& record = tiles.as_list().front();
        auto bytes = decode_blob(record);
        check_tile(bytes);
        tc_navmesh_tile tile{integer(record, "x"), integer(record, "y"), integer(record, "layer"),
                             bytes.data(), bytes.size()};
        if (version == 3) {
            const auto graph = decode_blob(field(document, "surface_graph"));
            if (destination)
                set_baked_navmesh_tile(*destination, tile, graph);
            else
                (void)decode_surface_graph(graph, bytes);
        } else {
            DetourQuerySession session;
            if (!session.load_single_tile_data(bytes, name))
                throw std::runtime_error("cannot initialize Detour query for '" + name + "'");
            if (destination && !tc_navmesh_set_tiles(destination, &tile, 1))
                throw std::runtime_error("cannot store Detour tile");
        }
        if (destination && !tc_navmesh_set_metadata(destination, name.c_str(), agent.c_str(), coordinates.c_str()))
            throw std::runtime_error("cannot store Detour metadata");
    }
} // namespace termin

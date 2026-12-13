#include <termin/navmesh/surface_graph_resource.hpp>

#include <stdexcept>
#include <tcbase/tc_log.hpp>
#include <termin/navmesh/surface_graph_codec.hpp>
#include <termin/navmesh/tc_navmesh_registry.h>

// The C registry owns this attachment for precisely the lifetime of the tile data.
struct tc_navmesh_surface {
    std::shared_ptr<const termin::BakedSurfaceGraph> baked;
};

namespace termin {
    namespace {
        void attach(tc_navmesh& resource, std::unique_ptr<tc_navmesh_surface> surface) {
            const auto& baked = *surface->baked;
            const auto& graph = baked.graph;
            auto bytes = [](const auto& items) {
                return items.capacity() * sizeof(items.front());
            };
            resource.surface_bytes = sizeof(tc_navmesh_surface) + sizeof(baked) + bytes(baked.boundaries) +
                                     bytes(baked.neighbors) + bytes(graph.faces) + bytes(graph.portals) +
                                     bytes(graph.outgoing);
            for (const auto& face : graph.faces)
                resource.surface_bytes += bytes(face.vertices);
            for (const auto& outgoing : graph.outgoing)
                resource.surface_bytes += bytes(outgoing);
            resource.surface = surface.release();
            resource.free_surface = [](tc_navmesh_surface* value) {
                delete value;
            };
        }
    } // namespace

    void
    set_baked_navmesh_tile(tc_navmesh& resource, const tc_navmesh_tile& tile, std::span<const unsigned char> encoded) {
        try {
            if (!tile.data)
                throw std::runtime_error("missing Detour tile");
            auto surface = std::make_unique<tc_navmesh_surface>();
            surface->baked =
                std::make_shared<BakedSurfaceGraph>(decode_surface_graph(encoded, {tile.data, tile.data_size}));
            if (!tc_navmesh_set_tiles(&resource, &tile, 1))
                throw std::runtime_error("cannot store Detour tile");
            attach(resource, std::move(surface));
        } catch (const std::exception& error) {
            tc_log_error("[NavMesh] Cannot load baked graph for '%s': %s", resource.uuid, error.what());
            throw;
        }
    }

    std::shared_ptr<const BakedSurfaceGraph> resource_surface_graph(tc_navmesh& resource,
                                                                    const DetourSurfaceSnapshot& snapshot) {
        if (!resource.surface) {
            auto surface = std::make_unique<tc_navmesh_surface>();
            surface->baked = std::make_shared<BakedSurfaceGraph>(bake_surface_graph(snapshot));
            attach(resource, std::move(surface));
        }
        return resource.surface->baked;
    }
} // namespace termin

#pragma once

#include <cstddef>
#include <tgfx/tgfx_mesh_handle.hpp>
#include <vector>

namespace termin {

    struct NavMeshDebugVertex {
        float position[3];
        float color[4];
    };
    static_assert(sizeof(NavMeshDebugVertex) == sizeof(float) * 7);
    static_assert(offsetof(NavMeshDebugVertex, position) == 0);
    static_assert(offsetof(NavMeshDebugVertex, color) == sizeof(float) * 3);

    inline TcMesh make_navmesh_debug_mesh(const std::vector<NavMeshDebugVertex>& vertices,
                                          const std::vector<uint32_t>& indices,
                                          const char* name,
                                          tc_draw_mode mode = TC_DRAW_TRIANGLES) {
        if (vertices.empty() || indices.empty())
            return {};
        tc_vertex_layout layout{};
        tc_vertex_layout_init(&layout);
        tc_vertex_layout_add(&layout, "position", 3, TC_ATTRIB_FLOAT32, 0);
        tc_vertex_layout_add(&layout, "color", 4, TC_ATTRIB_FLOAT32, 1);

        // The raw buffer hash alone cannot distinguish lines from triangles.
        char hash[TC_UUID_SIZE];
        tc_mesh_compute_uuid(
            vertices.data(), vertices.size() * sizeof(NavMeshDebugVertex), indices.data(), indices.size(), hash);
        TcMeshCreateInfo info;
        info.data = {vertices.data(), vertices.size(), indices.data(), indices.size(), &layout};
        info.name = name;
        info.uuid_hint = std::string(mode == TC_DRAW_LINES ? "navmesh-lines-" : "navmesh-triangles-") + hash;
        info.draw_mode = mode;
        return TcMesh::from_interleaved(info);
    }

} // namespace termin

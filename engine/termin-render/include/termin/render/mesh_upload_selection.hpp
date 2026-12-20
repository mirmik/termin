#pragma once

#include <core/tc_scene_pool.h>
#include <map>
#include <span>
#include <termin/render/render_export.hpp>
#include <tgfx/resources/tc_graphics_resource.h>
#include <tgfx/tgfx_mesh_handle.hpp>
#include <tgfx2/tc_mesh_buffer_cache.hpp>
#include <vector>

namespace termin {
    // On the scene owner after lightmap publication. Only read resident roots
    // and their current UV variants. Bounds and uploads share this snapshot.
    RENDER_API std::vector<TcMeshRead> collect_scene_meshes(tc_scene_handle scene,
                                                            std::span<const tc_graphics_resource> roots);

    // The returned reads pin the selected buffers independently of the scene.
    using MeshUploadSelection = std::map<tgfx::TcMeshBufferKey, TcMeshRead>;
    RENDER_API MeshUploadSelection collect_mesh_uploads(std::span<const TcMeshRead> meshes,
                                                        size_t minimum_bytes = 2 * 1024 * 1024);
} // namespace termin

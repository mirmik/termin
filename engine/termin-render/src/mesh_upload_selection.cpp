#include <termin/render/mesh_upload_selection.hpp>

#include <algorithm>
#include <core/tc_scene_render_state.h>

namespace termin {
    namespace {
        auto identity(tc_mesh_handle handle) {
            return std::pair{handle.index, handle.generation};
        }

        auto source_key(const TcMeshRead& mesh) {
            return identity(mesh->handle);
        }

        struct Inputs {
            std::vector<TcMeshRead> meshes;
            size_t sources = 0;

            void add(tc_mesh_handle handle) {
                if (auto read = TcMeshRead::read(handle))
                    meshes.push_back(std::move(read));
            }

            static void visit(tc_mesh_handle source, tc_mesh_handle derived, void* user) {
                auto& inputs = *static_cast<Inputs*>(user);
                const auto roots = std::span(inputs.meshes).first(inputs.sources);
                if (std::ranges::binary_search(roots, identity(source), {}, source_key))
                    inputs.add(derived);
            }
        };
    } // namespace

    std::vector<TcMeshRead> collect_scene_meshes(tc_scene_handle scene, std::span<const tc_graphics_resource> roots) {
        Inputs inputs;
        for (const auto& root : roots)
            if (root.kind == TC_GRAPHICS_MESH)
                inputs.add(root.handle);
        // Keep a sorted prefix of pinned sources for matching receivers. Several
        // receivers may share one source but have different published UVs.
        std::ranges::sort(inputs.meshes, {}, source_key);
        inputs.sources = inputs.meshes.size();
        tc_scene_visit_lightmap_meshes(scene, Inputs::visit, &inputs);
        return std::move(inputs.meshes);
    }

    MeshUploadSelection collect_mesh_uploads(std::span<const TcMeshRead> meshes, size_t minimum_bytes) {
        MeshUploadSelection selected;
        for (const auto& mesh : meshes) {
            const auto info = tgfx::describe_mesh_buffers(mesh.get());
            if (info && info.size_bytes() >= minimum_bytes)
                selected.try_emplace(info.key, mesh);
        }
        return selected;
    }
} // namespace termin

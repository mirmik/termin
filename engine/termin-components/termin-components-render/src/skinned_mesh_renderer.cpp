#include <cstdint>
#include <tcbase/tc_log.hpp>
#include <termin/entity/entity.hpp>
#include <termin/render/skeleton_controller.hpp>
#include <termin/render/skinned_mesh_renderer.hpp>

namespace termin {

    void SkinnedMeshRenderer::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<SkinnedMeshRenderer>(
            "SkinnedMeshRenderer", "termin-components-render", "MeshRenderer");
        descriptor.category("Rendering").require("MeshComponent");
        (void)descriptor.commit();
    }

    SkinnedMeshRenderer::SkinnedMeshRenderer()
        : MeshRenderer("SkinnedMeshRenderer") {
        tc_drawable_set_lightmap_source(&_c, nullptr);
    }

    SkinnedMeshRenderer::~SkinnedMeshRenderer() = default;

    void SkinnedMeshRenderer::set_skeleton_controller(SkeletonController* controller) {
        _skeleton_controller.reset(controller);
    }

    void SkinnedMeshRenderer::resolve_skeleton_controller() {
        if (_skeleton_controller.valid() || !entity().valid()) {
            return;
        }

        Entity owner = entity();

        auto try_resolve_on_entity = [this](Entity candidate) -> bool {
            if (!candidate.valid()) {
                return false;
            }
            Component* controller = candidate.get_component_by_type("SkeletonController");
            if (controller != nullptr) {
                _skeleton_controller.reset(dynamic_cast<SkeletonController*>(controller));
                return _skeleton_controller.valid();
            }
            return false;
        };

        if (try_resolve_on_entity(owner)) {
            return;
        }

        // Scene copy/deserialization does not preserve transient CmpRef values.
        // Imported GLB meshes may be nested below Armature or intermediate nodes,
        // while the SkeletonController lives on the model root.
        Entity ancestor = owner.parent();
        while (ancestor.valid()) {
            if (try_resolve_on_entity(ancestor)) {
                return;
            }
            ancestor = ancestor.parent();
        }
    }

    SkeletonInstance* SkinnedMeshRenderer::skeleton_instance() {
        resolve_skeleton_controller();
        SkeletonController* ctrl = _skeleton_controller.get();
        if (!ctrl) {
            return nullptr;
        }
        return ctrl->skeleton_instance();
    }

    void SkinnedMeshRenderer::update_bone_matrices() {
        resolve_skeleton_controller();
        SkeletonController* controller = _skeleton_controller.get();
        SkeletonInstance* si = controller ? controller->skeleton_instance() : nullptr;
        if (si == nullptr) {
            _bone_count = 0;
            _bone_matrices_flat.clear();
            return;
        }

        // Skinning shader applies this renderer's u_model after bone matrices.
        // Compute bones in renderer-local space to avoid mixing Armature/root space
        // with per-mesh draw space.
        if (!entity().valid() || !controller->update_skeleton_instance(entity())) {
            tc::Log::error("[SkinnedMeshRenderer::update_bone_matrices] failed to update skeleton instance");
            _bone_count = 0;
            _bone_matrices_flat.clear();
            return;
        }

        // Get bone count
        _bone_count = si->bone_count();
        if (_bone_count == 0) {
            _bone_matrices_flat.clear();
            return;
        }

        // Resize buffer
        _bone_matrices_flat.resize(_bone_count * 16);

        // Synchronize and convert the complete pose once, rather than resolving
        // the skeleton resource separately for every bone.
        if (!si->get_bone_matrices_float(_bone_matrices_flat.data())) {
            tc::Log::error("[SkinnedMeshRenderer::update_bone_matrices] failed to copy bone matrices");
            _bone_count = 0;
            _bone_matrices_flat.clear();
        }
    }

    void SkinnedMeshRenderer::prepare_mesh_render_items() {
        update_bone_matrices();
    }

    void SkinnedMeshRenderer::populate_mesh_render_item(tc_render_item& item) {
        if (_bone_count <= 0 || _bone_matrices_flat.empty()) {
            // Without a skeleton payload this draw uses undeformed vertices.
            item.flags |= TC_RENDER_ITEM_FLAG_CONSERVATIVE_MESH_BOUNDS;
            return;
        }

        // User-approved approximation (#2898): cull against the original
        // submesh AABB, while retaining the actual skinning payload for drawing.
        // Animated geometry is not guaranteed to stay inside these bounds.
        item.flags &= ~TC_RENDER_ITEM_FLAG_CONSERVATIVE_MESH_BOUNDS;
        item.flags |= TC_RENDER_ITEM_FLAG_HAS_SKINNING_MATRICES |
                      TC_RENDER_ITEM_FLAG_UNDEFORMED_SKINNED_MESH_BOUNDS;
        item.payload.mesh.skinning_matrices = _bone_matrices_flat.data();
        item.payload.mesh.skinning_matrix_count = static_cast<uint32_t>(_bone_count);
    }

    void SkinnedMeshRenderer::start() {
        Component::start();
        resolve_skeleton_controller();
    }

} // namespace termin

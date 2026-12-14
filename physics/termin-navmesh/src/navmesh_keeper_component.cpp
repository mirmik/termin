#include <termin/navmesh/navmesh_keeper_component.hpp>

#include <cstring>
#include <tcbase/tc_log.hpp>
#include <termin/entity/component_registry.hpp>
#include <termin/navmesh/detour_navmesh_asset_utils.hpp>
#include <termin/navmesh/navmesh_query_space.hpp>
#include <termin/navmesh/tc_navmesh_handle.hpp>
#include <termin/tc_scene.hpp>

#include "navmesh_debug_geometry.hpp"

namespace termin {

    namespace {

        Mat44f to_mat44f(const Mat44& value) {
            Mat44f result;
            for (int i = 0; i < 16; ++i) {
                result.data[i] = static_cast<float>(value.data[i]);
            }
            return result;
        }

    } // namespace

    NavMeshKeeperComponent::NavMeshKeeperComponent()
        : CxxComponent("NavMeshKeeperComponent") {
        install_drawable_vtable(&_c);
        install_render_lifecycle(&_c);
    }

    void NavMeshKeeperComponent::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<NavMeshKeeperComponent>(
            "NavMeshKeeperComponent", "termin-navmesh", "Component");
        descriptor.category("Navigation");
        descriptor.inspect().add_with_accessors<NavMeshKeeperComponent, TcNavMesh>(
            "NavMeshKeeperComponent",
            "navmesh",
            "NavMesh",
            "navmesh_handle",
            [](NavMeshKeeperComponent* self) { return TcNavMesh::from_uuid(self->navmesh_uuid); },
            [](NavMeshKeeperComponent* self, TcNavMesh value) {
                const char* uuid = value.uuid();
                self->navmesh_uuid = uuid ? uuid : "";
            });
        (void)descriptor.commit();
    }

    bool NavMeshKeeperComponent::DebugMeshCache::matches(const std::string& requested_uuid) const {
        if (uuid != requested_uuid)
            return false;
        if (tc_navmesh_handle_is_invalid(handle))
            return !tc_navmesh_contains(requested_uuid.c_str());
        // A recycled handle can have the same UUID and tile revision.
        return tc_navmesh_is_valid(handle) && tc_navmesh_get(handle)->tile_version == tile_version;
    }

    void NavMeshKeeperComponent::retry_failed_debug_mesh_load() {
        if (!_debug.mesh.is_valid())
            _debug = {};
    }

    bool NavMeshKeeperComponent::ensure_debug_mesh_loaded() {
        if (_debug.matches(navmesh_uuid))
            return _debug.mesh.is_valid();

        _debug = {};
        if (navmesh_uuid.empty())
            return false;
        _debug.uuid = navmesh_uuid;
        const TcNavMesh navmesh = TcNavMesh::from_uuid(navmesh_uuid);
        _debug.handle = navmesh.handle;
        if (!navmesh.is_valid()) {
            tc_log_warn("[NavMeshKeeperComponent] navmesh not found for uuid=%s", navmesh_uuid.c_str());
            return false;
        }
        _debug.mesh = build_detour_debug_mesh(navmesh);
        // The lazy loader can publish tiles during the build.
        _debug.tile_version = navmesh.tile_version();
        return _debug.mesh.is_valid();
    }

    tc_phase_mask NavMeshKeeperComponent::get_phase_mask() const {
        if (navmesh_uuid.empty()) {
            return TC_PHASE_NONE;
        }
        return TC_PHASE_EDITOR_DEBUG;
    }

    void NavMeshKeeperComponent::prepare_render(const RenderPrepareContext& context) {
        if (navmesh_debug_geometry_enabled(context.scene()) && ensure_debug_mesh_loaded()) {
            get_or_create_navmesh_debug_material(_navmesh_debug_material);
        }
    }

    template <typename Visit>
    bool NavMeshKeeperComponent::visit_material_phases(const tc_render_item_collect_context& context, Visit&& visit) {
        if (context.phase != TC_PHASE_NONE && context.phase != TC_PHASE_EDITOR_DEBUG) {
            return true;
        }
        if (!navmesh_debug_geometry_visible(entity().scene().handle(), context.render_category_mask)) {
            return true;
        }
        if (!_debug.mesh.is_valid() || !_debug.matches(navmesh_uuid)) {
            return true;
        }

        const TcMaterial mat = _navmesh_debug_material;
        const auto material = mat.read_loaded();
        const auto mesh = _debug.mesh.read();
        if (!material || !mesh || mesh->index_count == 0) {
            return true;
        }

        const tc_material_phase* phases[TC_MATERIAL_MAX_PHASES];
        const size_t count =
            tc_material_get_phases_for_phase(material.get(), TC_PHASE_EDITOR_DEBUG, phases, TC_MATERIAL_MAX_PHASES);
        for (size_t i = 0; i < count; ++i) {
            if (!visit(*mesh, mat, phases[i])) {
                return false;
            }
        }
        return true;
    }

    bool NavMeshKeeperComponent::collect_materials(const tc_render_item_collect_context& context, tc_material_sink& sink) {
        if (!sink.emit) {
            tc_log_error("[NavMeshKeeperComponent] cannot emit materials: sink callback is null");
            return false;
        }
        return visit_material_phases(context, [&](const tc_mesh&, const TcMaterial& mat, const tc_material_phase*) {
            return sink.emit(mat.handle, sink.user_data);
        });
    }

    bool NavMeshKeeperComponent::collect_render_items(const tc_render_item_collect_context& context,
                                                      tc_render_item_sink& sink) {
        if (!sink.emit) {
            tc_log_error("[NavMeshKeeperComponent] cannot emit render items: sink callback is null");
            return false;
        }
        // Preserve lazy collection for standalone callers outside the scene lifecycle.
        if ((context.phase == TC_PHASE_NONE || context.phase == TC_PHASE_EDITOR_DEBUG) &&
            navmesh_debug_geometry_visible(entity().scene().handle(), context.render_category_mask) &&
            ensure_debug_mesh_loaded()) {
            get_or_create_navmesh_debug_material(_navmesh_debug_material);
        }
        Mat44f model;
        bool has_model = false;
        return visit_material_phases(context, [&](const tc_mesh& mesh, const TcMaterial& mat, const tc_material_phase* phase) {
            if (!has_model) {
                model = get_model_matrix(entity());
                has_model = true;
            }
            tc_render_item item{};
            item.kind = TC_RENDER_ITEM_KIND_MESH;
            item.flags = TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX | TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE;
            item.geometry_id = 0;
            item.material_phase = phase;
            item.material = mat.handle;
            item.material_phase_index = phase->owner_phase_index;
            std::memcpy(item.model_matrix, model.data, sizeof(float) * 16);
            item.payload.mesh.mesh_handle = mesh.handle;
            item.payload.mesh.geometry = &mesh;
            item.payload.mesh.submesh_index = 0;
            return sink.emit(&item, sink.user_data);
        });
    }

    Mat44f NavMeshKeeperComponent::get_model_matrix(const Entity& entity) const {
        if (!entity.valid()) {
            tc_log_error("[NavMeshKeeperComponent] cannot compute debug model matrix: entity is invalid");
            return Mat44f::identity();
        }

        const Pose3 bake_frame = navmesh_bake_frame_from_transform(entity.transform());
        return to_mat44f(bake_frame.as_mat44());
    }

} // namespace termin

#include <nanobind/nanobind.h>
#include <nanobind/stl/optional.h>

#include <termin/entity/entity.hpp>
#include <termin/render/drawable.hpp>
#include <termin/render/python_render_item.hpp>
#include <tgfx/tgfx_material_phase_handle.hpp>

extern "C" {
#include <tgfx/resources/tc_material.h>
#include <tgfx/resources/tc_material_registry.h>
}

namespace nb = nanobind;

namespace termin {

    PythonRenderItem
    PythonRenderItem::mesh(const TcMesh& mesh, const tc_material_phase* phase, int geometry_id, size_t submesh_index) {
        PythonRenderItem result{};
        result.item.kind = TC_RENDER_ITEM_KIND_MESH;
        result.item.flags = TC_RENDER_ITEM_FLAG_NONE;
        result.item.geometry_id = geometry_id;
        result.item.material_phase = phase;
        result.item.material = tc_material_handle_invalid();
        result.item.material_phase_index = SIZE_MAX;
        if (phase) {
            result.item.flags |= TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE;
            result.material_version = TcMaterialRead::retain(phase->owner_version);
            if (!result.material_version ||
                !tc_material_find_phase_ref(phase, &result.item.material, &result.item.material_phase_index))
                throw std::runtime_error("RenderItem.mesh requires a phase from a material version");
            result.material_owner = TcMaterial(result.item.material);
        }
        result.mesh_owner = mesh;
        result.item.payload.mesh.mesh_handle = mesh.handle;
        result.item.payload.mesh.submesh_index = submesh_index;
        return result;
    }

    void bind_drawable(nb::module_& m) {
        nb::module_::import_("termin.materials._materials_native");
        nb::module_::import_("termin.mesh._mesh_native");

        m.attr("RENDER_ITEM_KIND_MESH") = nb::int_(static_cast<int>(TC_RENDER_ITEM_KIND_MESH));
        m.attr("RENDER_ITEM_COLLECT_ALLOW_MISSING_MATERIAL_PHASE") =
            nb::int_(static_cast<int>(TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE));

        nb::class_<PhaseDrawCall>(m, "PhaseDrawCall")
            .def(nb::init<>())
            .def_rw("entity", &PhaseDrawCall::entity)
            .def_prop_rw(
                "phase",
                [](PhaseDrawCall& self) -> std::optional<TcMaterialPhaseRef> {
                    if (!self.material_owner.is_valid())
                        return std::nullopt;
                    auto held = self.material_owner.read_loaded();
                    if (!held.get_phase(self.phase_index))
                        return std::nullopt;
                    return TcMaterialPhaseRef{self.material_owner, self.phase_index};
                },
                [](PhaseDrawCall& self, const std::optional<TcMaterialPhaseRef>& phase) {
                    if (phase && phase->snapshot)
                        throw std::runtime_error("PhaseDrawCall requires a live material phase");
                    self.material_owner = phase ? phase->material : TcMaterial();
                    self.phase_index = phase ? phase->index : SIZE_MAX;
                })
            .def_rw("priority", &PhaseDrawCall::priority)
            .def_rw("geometry_id", &PhaseDrawCall::geometry_id);

        nb::class_<PythonRenderItem>(m, "RenderItem")
            .def(nb::init<>())
            .def_static(
                "mesh",
                [](const TcMesh& mesh, const std::optional<TcMaterialPhaseRef>& phase, int geometry_id, size_t submesh_index) {
                    auto version = phase ? phase->read() : TcMaterialRead{};
                    return PythonRenderItem::mesh(
                        mesh, phase ? version.get_phase(phase->index) : nullptr, geometry_id, submesh_index);
                },
                nb::arg("mesh"),
                nb::arg("phase") = nb::none(),
                nb::arg("geometry_id") = 0,
                nb::arg("submesh_index") = 0)
            .def_prop_ro("phase", [](const PythonRenderItem& self) -> std::optional<TcMaterialPhaseRef> {
                if (!self.material_version)
                    return std::nullopt;
                return TcMaterialPhaseRef{{}, self.item.material_phase_index, self.material_version};
            })
            .def_prop_ro("kind", [](const PythonRenderItem& self) { return self.item.kind; })
            .def_prop_ro("geometry_id", [](const PythonRenderItem& self) { return self.item.geometry_id; });
    }

} // namespace termin

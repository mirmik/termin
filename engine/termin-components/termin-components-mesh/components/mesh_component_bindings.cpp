#include <nanobind/nanobind.h>
#include <nanobind/stl/vector.h>

#include <components/mesh_component.hpp>
#include <termin/bindings/entity_helpers.hpp>

namespace nb = nanobind;
using namespace termin;

NB_MODULE(_components_mesh_native, m) {
    m.doc() = "Native mesh component bindings";

    nb::module_::import_("termin.scene._scene_native");

    nb::class_<MeshComponent, CxxComponent>(m, "MeshComponent")
        .def("__init__", [](nb::handle self) { cxx_component_init<MeshComponent>(self); })
        .def_prop_rw(
            "mesh",
            [](MeshComponent& c) -> TcMesh& { return c.mesh; },
            [](MeshComponent& c, const TcMesh& v) { c.set_mesh(v); })
        .def("get_mesh", [](MeshComponent& c) -> TcMesh& { return c.get_mesh(); })
        .def("set_mesh", &MeshComponent::set_mesh)
        .def("set_generated_mesh", &MeshComponent::set_generated_mesh)
        .def("set_mesh_by_name", &MeshComponent::set_mesh_by_name)
        .def("notify_mesh_changed", &MeshComponent::notify_mesh_changed)
        .def_prop_rw("morph_weights", &MeshComponent::morph_weights, &MeshComponent::set_morph_weights)
        .def_prop_ro("animated_morph_weights", &MeshComponent::animated_morph_weights)
        .def_prop_ro("mesh_is_generated", &MeshComponent::mesh_is_generated)
        .def_prop_ro("mesh_revision", &MeshComponent::mesh_revision)
        .def("get_mesh_offset_matrix", &MeshComponent::get_mesh_offset_matrix);
}

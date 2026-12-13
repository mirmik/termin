#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/string.h>

#include <tcbase/tc_log.hpp>
#include <termin/render/surface_bake_pass.hpp>
#include <tgfx/tgfx_material_handle.hpp>

namespace nb = nanobind;

namespace termin {

    void bind_surface_bake_pass(nb::module_& m) {
        using Vertices = nb::ndarray<nb::numpy, const float, nb::shape<-1, 3, 12>, nb::c_contig, nb::device::cpu>;
        using Output = nb::ndarray<nb::numpy, float, nb::c_contig, nb::device::cpu>;
        nb::class_<SurfaceBakePass>(m, "SurfaceBakePass")
            .def(nb::init<>())
            .def("configure_shader_artifacts",
                 &SurfaceBakePass::configure_shader_artifacts,
                 nb::kw_only(),
                 nb::arg("artifact_root"),
                 nb::arg("cache_root"),
                 nb::arg("compiler_path"),
                 nb::arg("dev_compile_enabled"))
            .def(
                "bake",
                [](SurfaceBakePass& self, const TcMaterial& material, Vertices vertices, int resolution) {
                    if (resolution < 1 || resolution > 32) {
                        tc::Log::error("[SurfaceBakePass] resolution must be in [1, 32]");
                        throw nb::value_error("SurfaceBakePass resolution must be in [1, 32]");
                    }
                    auto shape = nb::make_tuple(vertices.shape(0), resolution, resolution, 12);
                    auto result = nb::module_::import_("numpy").attr("empty")(shape, nb::arg("dtype") = "float32");
                    auto output = nb::cast<Output>(result);
                    self.bake(material,
                              {vertices.data(), vertices.size()},
                              static_cast<uint32_t>(resolution),
                              {output.data(), output.size()});
                    return result;
                },
                nb::arg("material"),
                nb::arg("vertices").noconvert(),
                nb::arg("resolution"),
                "Evaluate an opaque standard PBR surface on float32 [N,3,12] world-space triangles. "
                "Return float32 [N,R,R,12] base/AO, normal/roughness and metallic/emission.");
    }

} // namespace termin

#include <nanobind/nanobind.h>

#include "termin/bindings/engine/engine_core_bindings.hpp"
#include "termin/bindings/modules/term_modules_integration_bindings.hpp"
#include "termin/bindings/scene/scene_manager_bindings.hpp"
#include "world_controller_bindings.hpp"

namespace nb = nanobind;

namespace termin {
    void bind_rendering_manager(nb::module_& m);
    void bind_scene_render_ext(nb::module_& m);
    void bind_scene_resources(nb::module_& m);
} // namespace termin

NB_MODULE(_engine_native, m) {
    m.doc() = "Engine/runtime native module for termin";

    nb::module_::import_("termin.scene._scene_native");
    nb::module_::import_("termin.display._display_native");
    nb::module_::import_("termin.viewport._viewport_native");
    nb::module_::import_("termin.render_framework._render_framework_native");

    auto scene_module = m.def_submodule("scene", "Scene management");
    auto render_module = m.def_submodule("render", "Rendering management");
    auto modules_module = m.def_submodule("modules", "Modules integration");

    termin::bind_scene_manager(scene_module);
    termin::bind_rendering_manager(render_module);
    nb::module_::import_("termin.render._render_native")
        .attr("_set_render_attachment_context_wrapper")(
            render_module.attr("RenderAttachmentContext").attr("_from_capsule"));
    termin::bind_term_modules_integration(modules_module);
    termin::bind_scene_render_ext(m);
    termin::bind_scene_resources(m);
    termin::python::bind_world_controller(m);
    termin::bind_engine_core(m);
}

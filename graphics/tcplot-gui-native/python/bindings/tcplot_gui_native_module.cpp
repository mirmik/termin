#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/string.h>

#include <stdexcept>

#include <tcplot/gui_native/plot3d.hpp>
#include "scientific_chart3d_bindings.hpp"
#include <tcplot/gui_native/widget_registration.hpp>
#include <termin/gui_native/tc_document.hpp>
#include <termin/gui_native/widget.hpp>

namespace nb = nanobind;

void bind_plot2d(nb::module_& module);

namespace {

    using Array = nb::ndarray<const double, nb::c_contig, nb::device::cpu>;

    class Plot3DAccess {
    public:
        Plot3DAccess(termin::gui_native::TcDocument document, uint32_t index, uint32_t generation)
            : document_(document),
              handle_{index, generation} {
            (void)get();
        }

        tcplot::gui_native::Plot3D& get() const {
            tc_widget* widget = tc_ui_document_resolve_widget(document_.handle(), handle_);
            if (!widget || widget->native_language != TC_LANGUAGE_CXX || !widget->body) {
                throw std::runtime_error("tcplot Plot3D access refers to a stale or incompatible widget");
            }
            auto* base = static_cast<termin::gui_native::Widget*>(widget->body);
            auto* plot = dynamic_cast<tcplot::gui_native::Plot3D*>(base);
            if (!plot) {
                throw std::runtime_error("native widget is not termin.gui.Plot3D");
            }
            return *plot;
        }

        nb::tuple add_line(Array x,
                           Array y,
                           Array z,
                           float r,
                           float g,
                           float b,
                           float a,
                           float thickness) const {
            const tc_line_item3d_style style{r, g, b, a, thickness};
            return item_tuple(get().add_line(array_span(x), array_span(y), array_span(z), style));
        }

        nb::tuple add_scatter(Array x,
                              Array y,
                              Array z,
                              float r,
                              float g,
                              float b,
                              float a,
                              float size) const {
            const tc_scatter_item3d_style style{r, g, b, a, size};
            return item_tuple(get().add_scatter(array_span(x), array_span(y), array_span(z), style));
        }

        nb::tuple add_surface(Array x,
                              Array y,
                              Array z,
                              uint32_t rows,
                              uint32_t columns,
                              float r,
                              float g,
                              float b,
                              float a,
                              uint32_t colormap,
                              bool wireframe) const {
            tc_surface_item3d_style style{};
            style.color_r = r;
            style.color_g = g;
            style.color_b = b;
            style.color_a = a;
            style.colormap = colormap;
            style.wireframe = wireframe ? 1u : 0u;
            style.surface_grid_row_step = 8;
            style.surface_grid_col_step = 8;
            style.surface_grid_width_px = 1.5f;
            style.surface_grid_r = 0.05f;
            style.surface_grid_g = 0.05f;
            style.surface_grid_b = 0.05f;
            style.surface_grid_a = 1.0f;
            return item_tuple(
                get().add_surface(array_span(x), array_span(y), array_span(z), rows, columns, style));
        }

        bool destroy_item(uint64_t scene_id, uint32_t index, uint32_t generation) const {
            return get().destroy_item({scene_id, index, generation});
        }

        tc_orbit_camera3d_state camera() const {
            tc_orbit_camera3d_state state{};
            if (!get().camera(state))
                throw std::runtime_error("tcplot Plot3D failed to read camera");
            return state;
        }

        void set_camera(const tc_orbit_camera3d_state& state) const {
            if (!get().set_camera(state))
                throw std::runtime_error("tcplot Plot3D rejected camera state; see native log");
        }

    private:
        static std::span<const double> array_span(const Array& value) {
            return {value.data(), value.size()};
        }

        static nb::tuple item_tuple(tc_plot_item3d_handle item) {
            return nb::make_tuple(item.scene_id, item.index, item.generation);
        }

        termin::gui_native::TcDocument document_;
        tc_widget_handle handle_{};
    };

} // namespace

NB_MODULE(_plot_gui_native, module) {
    nb::module_::import_("termin.gui_native._gui_native");
    // Reuse the retained camera state and core projection enum registered by tcplot.
    nb::module_::import_("termin.plot._plot_native");
    if (!tcplot::gui_native::register_plot_widget_types()) {
        throw std::runtime_error("failed to register tcplot native widget types");
    }

    bind_plot2d(module);

    nb::class_<Plot3DAccess> chart3d(module, "Plot3DAccess");
    tcplot_bindings::bind_scientific_chart3d(chart3d, [](Plot3DAccess& self) -> auto& { return self.get(); });
    chart3d
        .def(nb::init<termin::gui_native::TcDocument, uint32_t, uint32_t>())
        .def_prop_rw("camera", &Plot3DAccess::camera, &Plot3DAccess::set_camera)
        .def("add_line", &Plot3DAccess::add_line)
        .def("add_scatter", &Plot3DAccess::add_scatter)
        .def("add_surface", &Plot3DAccess::add_surface)
        .def("destroy_item", &Plot3DAccess::destroy_item)
        .def("clear", [](const Plot3DAccess& self) { self.get().clear(); })
        .def("set_axis_labels",
             [](const Plot3DAccess& self, const std::string& x, const std::string& y, const std::string& z) {
                 self.get().set_axis_labels(x.c_str(), y.c_str(), z.c_str());
             })
        .def("set_axis_scale", [](const Plot3DAccess& self, float x, float y, float z) {
            if (!self.get().set_axis_scale(x, y, z))
                throw std::runtime_error("tcplot Plot3D rejected axis scale");
        })
        .def("set_surface_shading", [](const Plot3DAccess& self, bool enabled, float strength) {
            if (!self.get().set_surface_shading(enabled, strength))
                throw std::runtime_error("tcplot Plot3D rejected surface shading");
        }, nb::arg("enabled"), nb::arg("strength") = 0.35f)
        .def("set_light_direction", [](const Plot3DAccess& self, float x, float y, float z) {
            if (!self.get().set_light_direction(x, y, z))
                throw std::runtime_error("tcplot Plot3D rejected light direction");
        })
        .def("set_colorbar",
             [](const Plot3DAccess& self,
                uint64_t scene_id,
                uint32_t index,
                uint32_t generation,
                const std::string& label) {
                 if (!self.get().set_colorbar({scene_id, index, generation}, label.c_str()))
                     throw std::runtime_error("tcplot Plot3D rejected colorbar surface");
             })
        .def("clear_colorbar", [](const Plot3DAccess& self) { self.get().clear_colorbar(); })
        .def("fit_camera", [](const Plot3DAccess& self) { self.get().fit_camera(); })
        .def("reset_camera", [](const Plot3DAccess& self) { self.get().reset_camera(); })
        .def("set_isometric_camera", [](const Plot3DAccess& self) { self.get().set_isometric_camera(); })
        .def_prop_ro("scene_id", [](const Plot3DAccess& self) { return self.get().scene_id(); })
        .def_prop_ro("item_count", [](const Plot3DAccess& self) { return self.get().item_count(); })
        .def_prop_ro("texture_id", [](const Plot3DAccess& self) { return self.get().texture_id(); });
}

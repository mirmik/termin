#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <tuple>

#include <tcplot/gui_native/plot2d.hpp>
#include <termin/gui_native/tc_document.hpp>
#include <termin/gui_native/widget.hpp>

namespace nb = nanobind;

namespace {

    using Array = nb::ndarray<const double, nb::c_contig, nb::device::cpu>;
    using Counts = nb::ndarray<const std::uint64_t, nb::ndim<1>, nb::c_contig, nb::device::cpu>;
    using Indices = nb::ndarray<const std::uint32_t, nb::ndim<1>, nb::c_contig, nb::device::cpu>;
    using Handle = std::tuple<std::uint64_t, std::uint32_t, std::uint32_t>;
    using Color = tcplot::SrgbColor;

    class Plot2DAccess {
    public:
        Plot2DAccess(termin::gui_native::TcDocument document, uint32_t index, uint32_t generation)
            : document_(document),
              handle_{index, generation} {
            (void)get();
        }

        tcplot::gui_native::Plot2D& get() const {
            tc_widget* widget = tc_ui_document_resolve_widget(document_.handle(), handle_);
            if (!widget || widget->native_language != TC_LANGUAGE_CXX || !widget->body) {
                throw std::runtime_error("tcplot Plot2D access refers to a stale or incompatible widget");
            }
            auto* base = static_cast<termin::gui_native::Widget*>(widget->body);
            auto* plot = dynamic_cast<tcplot::gui_native::Plot2D*>(base);
            if (!plot) {
                throw std::runtime_error("native widget is not termin.gui.Plot2D");
            }
            return *plot;
        }

        std::size_t add_line(float r, float g, float b, float a, float thickness) const {
            tcplot::PlotLineSeriesStyle2D style;
            style.color = {r, g, b, a};
            style.thickness_px = thickness;
            return get().add_line(style);
        }

        bool set_line_data(std::size_t index, Array x, Array y) const {
            return get().set_line_data(index, array_span(x), array_span(y));
        }

        bool append_line_data(std::size_t index, Array x, Array y) const {
            return get().append_line_data(index, array_span(x), array_span(y));
        }

        std::size_t add_scatter(float r, float g, float b, float a, float diameter) const {
            tcplot::PlotScatterSeriesStyle2D style;
            style.color = {r, g, b, a};
            style.diameter_px = diameter;
            return get().add_scatter(style);
        }

        bool set_scatter_data(std::size_t index, Array x, Array y) const {
            return get().set_scatter_data(index, array_span(x), array_span(y));
        }

        nb::tuple create_data_marker(double x, double y, const std::string& text, std::size_t snap_line_index) const {
            const auto handle = get().create_data_marker(x, y, text, snap_line_index);
            return nb::make_tuple(handle.layer_id, handle.index, handle.generation);
        }

    private:
        static std::span<const double> array_span(const Array& value) {
            return {value.data(), value.size()};
        }

        termin::gui_native::TcDocument document_;
        tc_widget_handle handle_{};
    };

    tc_graphic_item_handle unpack(Handle handle) {
        const auto [scene, index, generation] = handle;
        return {scene, index, generation};
    }

    tc_plot_color2d rgba(Color c) {
        return {c.r, c.g, c.b, c.a};
    }

    Color srgb(tc_plot_color2d c) {
        return {c.r, c.g, c.b, c.a};
    }

    tc_plot_xy2d xy(const Array& x, const Array& y) {
        if (x.ndim() != 1 || y.ndim() != 1 || x.size() != y.size())
            throw std::invalid_argument("expected equal length 1D data arrays");
        return {x.data(), y.data(), x.size()};
    }

    tc_plot_grid_view grid(const Array& x, const Array& y, const Array& z) {
        if (x.ndim() != 1 || y.ndim() != 1 || z.ndim() != 2 || z.shape(0) != y.size() || z.shape(1) != x.size())
            throw std::invalid_argument("grid must have shape (len(y), len(x))");
        return {x.data(), x.size(), y.data(), y.size(), z.data(), z.size()};
    }

    tc_plot_values values(const Array& a) {
        if (a.ndim() != 1)
            throw std::invalid_argument("expected a 1D data array");
        return {a.data(), a.size()};
    }

    tc_plot_polar_data2d polar(Array angle, Array radius, bool degrees) {
        return {xy(angle, radius), degrees};
    }

    tc_plot_histogram_data2d histogram(Array samples,
                                       Array edges,
                                       Counts counts,
                                       std::size_t bins,
                                       double min,
                                       double max,
                                       bool use_range,
                                       std::uint32_t mode) {
        return {values(samples),
                values(edges),
                counts.size() ? counts.data() : nullptr,
                counts.size(),
                bins,
                min,
                max,
                use_range,
                mode};
    }

    tc_plot_errorbar_data2d errorbar(Array x, Array y, Array xm, Array xp, Array ym, Array yp) {
        return {xy(x, y), values(xm), values(xp), values(ym), values(yp)};
    }

    tc_plot_cross_sections_data2d
    sections(Array x, Array y, Array z, std::uint32_t axis, std::uint32_t step, Indices indices, Array coordinates) {
        return {grid(x, y, z), {axis, step, indices.data(), indices.size(), coordinates.data(), coordinates.size()}};
    }

    tc_plot_contour_data2d contour(Array x, Array y, Array z, Array levels, std::size_t count) {
        return {grid(x, y, z), values(levels), count};
    }

    // Python styles are named tuples. Read a fresh snapshot for each edit,
    // so a failed update or a modified Python color cannot change a series.
    tc_plot_polar_style2d polar_style(Color color, Color marker, float width, float diameter, bool closed) {
        return {rgba(color), rgba(marker), width, diameter, closed};
    }
    tc_plot_histogram_style2d histogram_style(Color color, Color outline, float width) {
        return {rgba(color), rgba(outline), width};
    }
    tc_plot_stem_style2d
    stem_style(double base, Color color, Color marker, Color baseline, float width, float diameter, float base_width) {
        return {base, rgba(color), rgba(marker), rgba(baseline), width, diameter, base_width};
    }
    tc_plot_errorbar_style2d
    errorbar_style(Color color, Color marker, Color line, float width, float diameter, float cap, float line_width) {
        return {rgba(color), rgba(marker), rgba(line), width, diameter, cap, line_width};
    }
    tc_plot_cross_sections_style2d sections_style(float width) {
        return {width};
    }
    tc_plot_contour_style2d
    contour_style(Color color, float width, tcplot::SurfaceColorMap map, bool labels, std::uint32_t precision) {
        return {rgba(color), width, static_cast<std::uint32_t>(map), labels, precision};
    }

    nb::tuple snapshot(tc_plot_polar_style2d s) {
        return nb::make_tuple(srgb(s.color), srgb(s.marker_color), s.width_px, s.marker_px, s.closed != 0);
    }
    nb::tuple snapshot(tc_plot_histogram_style2d s) {
        return nb::make_tuple(srgb(s.fill), srgb(s.outline), s.width_px);
    }
    nb::tuple snapshot(tc_plot_stem_style2d s) {
        return nb::make_tuple(s.baseline,
                              srgb(s.color),
                              srgb(s.marker_color),
                              srgb(s.baseline_color),
                              s.width_px,
                              s.marker_px,
                              s.baseline_width_px);
    }
    nb::tuple snapshot(tc_plot_errorbar_style2d s) {
        return nb::make_tuple(srgb(s.color),
                              srgb(s.marker_color),
                              srgb(s.line_color),
                              s.width_px,
                              s.marker_px,
                              s.cap_px,
                              s.line_width_px);
    }
    nb::tuple snapshot(tc_plot_cross_sections_style2d s) {
        return nb::make_tuple(s.width_px);
    }
    nb::tuple snapshot(tc_plot_contour_style2d s) {
        return nb::make_tuple(
            srgb(s.color), s.width_px, static_cast<tcplot::SurfaceColorMap>(s.colormap), s.labels != 0, s.precision);
    }

    // ndarray arguments keep the backing arrays alive through the synchronous
    // native copy. The same view builder serves both creation and replacement.
    template <class Data, class... Args, class Style, class... Fields>
    void bind_series(nb::class_<Plot2DAccess>& access,
                     const std::string& kind,
                     Data (*view)(Args...),
                     Style (*style)(Fields...)) {
        using StyleTuple = std::tuple<Fields...>;
        access.def(("add_" + kind).c_str(),
                   [view, style](const Plot2DAccess& self,
                                 const std::string& name,
                                 bool legend,
                                 const StyleTuple& fields,
                                 Args... args) {
                       const auto h = self.get().add_scientific(view(args...), std::apply(style, fields), name, legend);
                       return Handle{h.scene_id, h.index, h.generation};
                   });
        access.def(("set_" + kind + "_data").c_str(), [view](const Plot2DAccess& self, Handle handle, Args... args) {
            self.get().set_scientific_data(unpack(handle), view(args...));
        });
        access.def("set_scientific_style", [style](const Plot2DAccess& self, Handle handle, const StyleTuple& fields) {
            self.get().set_scientific_style(unpack(handle), std::apply(style, fields));
        });
    }

    // Profiles are snapshots, independent of future replacements and of the
    // lifetime of the widget. Avoid creating a Python float per grid sample.
    nb::ndarray<nb::numpy, double> copy_array(std::span<const double> values) {
        auto data = std::make_unique<double[]>(values.size());
        std::copy(values.begin(), values.end(), data.get());
        nb::capsule owner(data.get(), [](void* p) noexcept { delete[] static_cast<double*>(p); });
        return {data.release(), {values.size()}, owner};
    }

} // namespace

void bind_plot2d(nb::module_& module) {
    nb::class_<Plot2DAccess> access(module, "Plot2DAccess");
    access.def(nb::init<termin::gui_native::TcDocument, uint32_t, uint32_t>(), nb::keep_alive<1, 2>())
        .def("add_line", &Plot2DAccess::add_line)
        .def("set_line_data", &Plot2DAccess::set_line_data)
        .def("append_line_data", &Plot2DAccess::append_line_data)
        .def("clear_lines", [](const Plot2DAccess& self) { self.get().clear_lines(); })
        .def("add_scatter", &Plot2DAccess::add_scatter)
        .def("set_scatter_data", &Plot2DAccess::set_scatter_data)
        .def("clear_scatters", [](const Plot2DAccess& self) { self.get().clear_scatters(); })
        .def("create_data_marker", &Plot2DAccess::create_data_marker)
        .def("set_title", [](const Plot2DAccess& self, const std::string& title) { self.get().set_title(title); })
        .def("set_axis_labels",
             [](const Plot2DAccess& self, const std::string& x, const std::string& y) {
                 self.get().set_x_label(x);
                 self.get().set_y_label(y);
             })
        .def("set_auto_fit", [](const Plot2DAccess& self, bool enabled) { self.get().set_auto_fit(enabled); })
        .def("set_view",
             [](const Plot2DAccess& self, double x_min, double x_max, double y_min, double y_max) {
                 self.get().set_view(x_min, x_max, y_min, y_max);
             })
        .def_prop_ro("line_count", [](const Plot2DAccess& self) { return self.get().line_count(); })
        .def_prop_ro("scatter_count", [](const Plot2DAccess& self) { return self.get().scatter_count(); });

    bind_series(access, "polar", polar, polar_style);
    bind_series(access, "histogram", histogram, histogram_style);
    bind_series(access, "stem", xy, stem_style);
    bind_series(access, "errorbar", errorbar, errorbar_style);
    bind_series(access, "cross_sections", sections, sections_style);
    bind_series(access, "contour", contour, contour_style);
    access.def("clear_scientific", [](const Plot2DAccess& self) { self.get().clear_scientific(); })
        .def("remove_scientific", [](const Plot2DAccess& self, Handle h) { self.get().remove_scientific(unpack(h)); })
        .def("scientific_visible",
             [](const Plot2DAccess& self, Handle h) { return self.get().scientific_visible(unpack(h)); })
        .def("set_scientific_visible",
             [](const Plot2DAccess& self, Handle h, bool visible) {
                 self.get().set_scientific_visible(unpack(h), visible);
             })
        .def("scientific_style",
             [](const Plot2DAccess& self, Handle h) {
                 return std::visit([](auto style) { return snapshot(style); },
                                   self.get().scientific(unpack(h)).style());
             })
        .def("scientific_nearest",
             [](const Plot2DAccess& self, Handle h, float x, float y, float radius) -> nb::object {
                 const auto& plot = self.get();
                 if (!(std::isfinite(x) && std::isfinite(y) && std::isfinite(radius) && radius >= 0))
                     throw std::invalid_argument(
                         "nearest requires finite coordinates and a nonnegative pixel distance");
                 if (!plot.scientific_visible(unpack(h)))
                     return nb::none();
                 const auto& item = plot.scientific(unpack(h));
                 const auto hit = item.nearest(x, y, radius);
                 if (!hit)
                     return nb::none();
                 nb::object count = nb::none();
                 if (item.kind() == TC_CHART_SERIES_HISTOGRAM_2D)
                     count = nb::int_(hit->count);
                 return nb::make_tuple(hit->index,
                                       hit->part,
                                       hit->x,
                                       hit->y,
                                       hit->x_min,
                                       hit->x_max,
                                       hit->y_min,
                                       hit->y_max,
                                       hit->coordinate,
                                       hit->distance_px,
                                       count);
             })
        .def("histogram_bins",
             [](const Plot2DAccess& self, Handle h) {
                 nb::list bins;
                 for (auto bin : self.get().scientific(unpack(h)).histogram_bins())
                     bins.append(nb::make_tuple(bin.left, bin.right, bin.count, bin.height));
                 return bins;
             })
        .def("contour_levels",
             [](const Plot2DAccess& self, Handle h) {
                 return copy_array(self.get().scientific(unpack(h)).contour_levels());
             })
        .def("profile_count",
             [](const Plot2DAccess& self, Handle h) { return self.get().scientific(unpack(h)).profile_count(); })
        .def("profile",
             [](const Plot2DAccess& self, Handle h, std::size_t index) {
                 const auto p = self.get().scientific(unpack(h)).profile(index);
                 return nb::make_tuple(
                     p.coordinate, p.name, srgb(p.style.color), p.style.visible != 0, copy_array(p.x), copy_array(p.y));
             })
        .def("set_profile",
             [](const Plot2DAccess& self,
                Handle h,
                std::size_t index,
                const std::optional<std::string>& name,
                const std::optional<Color>& color,
                std::optional<bool> visible) {
                 auto& plot = self.get();
                 auto style = plot.scientific(unpack(h)).profile(index).style;
                 if (color)
                     style.color = rgba(*color);
                 if (visible)
                     style.visible = *visible;
                 plot.set_profile(unpack(h), index, name ? name->c_str() : nullptr, &style);
             })
        .def("set_polar_axes",
             [](const Plot2DAccess& self,
                double min,
                double max,
                double zero,
                bool clockwise,
                bool degrees,
                std::uint32_t angular,
                std::uint32_t radial) {
                 self.get().set_polar_axes({min, max, zero, clockwise, degrees, angular, radial});
             })
        .def_prop_ro("polar_axes", [](const Plot2DAccess& self) {
            const auto a = self.get().polar_axes();
            return nb::make_tuple(a.radial_min,
                                  a.radial_max,
                                  a.zero_angle_rad,
                                  a.clockwise != 0,
                                  a.labels_in_degrees != 0,
                                  a.angular_ticks,
                                  a.radial_ticks);
        });
}

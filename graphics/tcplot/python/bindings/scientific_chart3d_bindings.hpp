#pragma once

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include <tcplot/retained_chart3d.h>
#include <tcplot/styles.hpp>

namespace tcplot_bindings {
    namespace nb = nanobind;

    namespace scientific3d {
        using Array = nb::ndarray<const double, nb::c_contig, nb::device::cpu>;
        using OptionalSrgbColor = std::optional<tcplot::SrgbColor>;
        using Map = std::optional<tcplot::SurfaceColorMap>;
        using Indices = std::optional<std::vector<uint32_t>>;
        using Coordinates = std::optional<std::vector<double>>;

        struct SurfaceGrid {
            std::span<const double> x, y, z;
            uint32_t rows, columns;
        };

        inline SurfaceGrid surface_grid(const Array& x, const Array& y, const Array& z) {
            if (x.ndim() != 2 || y.ndim() != 2 || z.ndim() != 2 ||
                x.shape(0) != y.shape(0) || x.shape(0) != z.shape(0) ||
                x.shape(1) != y.shape(1) || x.shape(1) != z.shape(1) ||
                x.shape(0) > UINT32_MAX || x.shape(1) > UINT32_MAX)
                throw std::invalid_argument("expected three 2D coordinate matrices of the same shape");
            return {{x.data(), x.size()}, {y.data(), y.size()}, {z.data(), z.size()},
                    static_cast<uint32_t>(x.shape(0)), static_cast<uint32_t>(x.shape(1))};
        }

        inline tc_plot_grid_view grid(const Array& x, const Array& y, const Array& z) {
            if (x.ndim() != 1 || y.ndim() != 1 || !x.size() || !y.size() ||
                !((z.ndim() == 1 && z.size() / y.size() == x.size() && z.size() % y.size() == 0) ||
                  (z.ndim() == 2 && z.shape(0) == y.size() && z.shape(1) == x.size())))
                throw std::invalid_argument("expected nonempty 1D axes and z shaped (len(y), len(x)) or flattened");
            return {x.data(), x.size(), y.data(), y.size(), z.data(), z.size()};
        }

        inline tc_plot_profile_selection selection(const std::string& axis, uint32_t step,
                                                   const Indices& indices, const Coordinates& coordinates) {
            if (axis != "x" && axis != "y")
                throw std::invalid_argument("waterfall axis must be 'x' or 'y'");
            if ((indices && indices->empty()) || (coordinates && coordinates->empty()))
                throw std::invalid_argument("a waterfall selection list must not be empty");
            return {axis == "x" ? 0u : 1u, step, indices ? indices->data() : nullptr, indices ? indices->size() : 0,
                    coordinates ? coordinates->data() : nullptr, coordinates ? coordinates->size() : 0};
        }

        inline tc_visual_color4f channels(const tcplot::SrgbColor& c) {
            return {c.r, c.g, c.b, c.a};
        }

        inline void mesh_style(tc_surface_item3d_style& style, uint32_t rows, uint32_t columns, bool hidden,
                               const OptionalSrgbColor& color, Map colormap) {
            style.wireframe = hidden ? TC_PLOT_SURFACE3D_MESH_HIDDEN : TC_PLOT_SURFACE3D_MESH;
            style.surface_grid_row_step = rows;
            style.surface_grid_col_step = columns;
            if (color) {
                style.color_r = color->r;
                style.color_g = color->g;
                style.color_b = color->b;
                style.color_a = color->a;
                style.colormap = TC_PLOT_COLORMAP3D_SOLID;
            }
            if (colormap)
                style.colormap = static_cast<uint32_t>(*colormap);
        }

        inline void waterfall_style(tc_waterfall_item3d_style& style, const OptionalSrgbColor& color, const OptionalSrgbColor& fill_color,
                                    std::optional<double> baseline, std::optional<bool> filled,
                                    std::optional<bool> cycle_colors) {
            if (color) {
                style.color = channels(*color);
                style.cycle_colors = 0;
            }
            if (fill_color)
                style.fill_color = channels(*fill_color);
            if (baseline)
                style.baseline = *baseline;
            if (filled)
                style.filled = *filled;
            if (cycle_colors)
                style.cycle_colors = *cycle_colors;
        }
    } // namespace scientific3d

    // Both the detached chart and the widget use the same Python contract.
    // Resolve the target per call so widget lifetime and paint invalidation
    // stay with the GUI adapter.
    template <class T, class Get>
    void bind_scientific_chart3d(nb::class_<T>& cls, Get get) {
        using namespace scientific3d;
        using namespace nb::literals;
        using Item = tc_plot_item3d_handle;
        cls.def("add_mesh",
                [get](T& self, Array x, Array y, Array z, OptionalSrgbColor color, Map colormap,
                      uint32_t row_step, uint32_t column_step, bool hidden) {
                    auto style = tc_plot_mesh_default_style3d();
                    mesh_style(style, row_step, column_step, hidden, color, colormap);
                    if (x.ndim() == 2 || y.ndim() == 2) {
                        const auto xyz = surface_grid(x, y, z);
                        return get(self).add_surface(xyz.x, xyz.y, xyz.z, xyz.rows, xyz.columns, style);
                    }
                    return get(self).add_mesh(grid(x, y, z), style);
                }, "x"_a, "y"_a, "z"_a, nb::kw_only(), "color"_a = nb::none(), "colormap"_a = nb::none(),
                "row_step"_a = 1, "column_step"_a = 1, "hidden"_a = true)
            .def("set_surface_grid",
                 [get](T& self, Item item, bool visible, uint32_t row_step, uint32_t column_step,
                       OptionalSrgbColor color, float width_px) {
                     auto& chart = get(self);
                     tc_surface_item3d_style style{};
                     if (!chart.surface_style(item, style))
                         return false;
                     const auto c = color.value_or(tcplot::styles::cycle_color(0));
                     style.surface_grid_visible = visible;
                     style.surface_grid_row_step = row_step;
                     style.surface_grid_col_step = column_step;
                     style.surface_grid_r = c.r;
                     style.surface_grid_g = c.g;
                     style.surface_grid_b = c.b;
                     style.surface_grid_a = c.a;
                     style.surface_grid_width_px = width_px;
                     return chart.set_surface_style(item, style);
                 }, "item"_a, "visible"_a, "row_step"_a, "column_step"_a, "color"_a, "width_px"_a = 1.5f)
            .def("set_surface_grid_data",
                 [get](T& self, Item item, Array x, Array y, Array z) {
                     if (x.ndim() == 2 || y.ndim() == 2) {
                         const auto xyz = surface_grid(x, y, z);
                         return get(self).set_surface_data(item, xyz.x, xyz.y, xyz.z, xyz.rows, xyz.columns);
                     }
                     return get(self).set_surface_grid_data(item, grid(x, y, z));
                 }, "item"_a, "x"_a, "y"_a, "z"_a)
            .def("set_surface_mesh",
                 [get](T& self, Item item, bool enabled, std::optional<uint32_t> row_step,
                       std::optional<uint32_t> column_step, std::optional<bool> hidden, OptionalSrgbColor color, Map colormap) {
                     auto& chart = get(self);
                     tc_surface_item3d_style style{};
                     if (!chart.surface_style(item, style))
                         return false;
                     if (enabled) {
                         const bool mesh = style.wireframe == TC_PLOT_SURFACE3D_MESH ||
                                           style.wireframe == TC_PLOT_SURFACE3D_MESH_HIDDEN;
                         mesh_style(style, row_step.value_or(mesh ? style.surface_grid_row_step : 1),
                                    column_step.value_or(mesh ? style.surface_grid_col_step : 1),
                                    hidden.value_or(style.wireframe != TC_PLOT_SURFACE3D_MESH), color, colormap);
                     } else {
                         style.wireframe = TC_PLOT_SURFACE3D_FILLED;
                     }
                     return chart.set_surface_style(item, style);
                 }, "item"_a, "enabled"_a = true, nb::kw_only(), "row_step"_a = nb::none(),
                 "column_step"_a = nb::none(), "hidden"_a = nb::none(),
                 "color"_a = nb::none(), "colormap"_a = nb::none())
            .def("set_surface_wireframe",
                 [get](T& self, Item item, bool enabled) {
                     auto& chart = get(self);
                     tc_surface_item3d_style style{};
                     if (!chart.surface_style(item, style))
                         return false;
                     style.wireframe = enabled ? TC_PLOT_SURFACE3D_WIREFRAME : TC_PLOT_SURFACE3D_FILLED;
                     return chart.set_surface_style(item, style);
                 }, "item"_a, "enabled"_a = true)
            .def("add_waterfall",
                 [get](T& self, Array x, Array y, Array z, const std::string& axis, uint32_t step,
                       const Indices& indices, const Coordinates& coordinates, OptionalSrgbColor color, OptionalSrgbColor fill_color,
                       double baseline, bool filled, std::optional<bool> cycle_colors) {
                     auto style = tc_plot_waterfall_default_style3d();
                     waterfall_style(style, color, fill_color, baseline, filled, cycle_colors);
                     return get(self).add_waterfall(grid(x, y, z), selection(axis, step, indices, coordinates), style);
                 }, "x"_a, "y"_a, "z"_a, nb::kw_only(), "axis"_a = "x", "step"_a = 1,
                 "indices"_a = nb::none(), "coordinates"_a = nb::none(), "color"_a = nb::none(),
                 "fill_color"_a = nb::none(), "baseline"_a = 0.0, "filled"_a = false, "cycle_colors"_a = nb::none())
            .def("set_waterfall_data",
                 [get](T& self, Item item, Array x, Array y, Array z, const std::optional<std::string>& axis,
                       std::optional<uint32_t> step, const Indices& indices, const Coordinates& coordinates) {
                     const bool retain = !axis && !step && !indices && !coordinates;
                     const auto selected = selection(axis.value_or("x"), step.value_or(1), indices, coordinates);
                     return get(self).set_waterfall_data(item, grid(x, y, z), retain ? nullptr : &selected);
                 }, "item"_a, "x"_a, "y"_a, "z"_a, nb::kw_only(), "axis"_a = nb::none(), "step"_a = nb::none(),
                 "indices"_a = nb::none(), "coordinates"_a = nb::none())
            .def("set_waterfall_selection",
                 [get](T& self, Item item, const std::string& axis, uint32_t step, const Indices& indices,
                       const Coordinates& coordinates) {
                     return get(self).set_waterfall_selection(item, selection(axis, step, indices, coordinates));
                 }, "item"_a, nb::kw_only(), "axis"_a = "x", "step"_a = 1, "indices"_a = nb::none(),
                 "coordinates"_a = nb::none())
            .def("set_waterfall_style",
                 [get](T& self, Item item, OptionalSrgbColor color, OptionalSrgbColor fill_color, std::optional<double> baseline,
                       std::optional<bool> filled, std::optional<bool> cycle_colors) {
                     auto& chart = get(self);
                     tc_waterfall_item3d_style style{};
                     if (!chart.waterfall_style(item, style))
                         return false;
                     waterfall_style(style, color, fill_color, baseline, filled, cycle_colors);
                     return chart.set_waterfall_style(item, style);
                 }, "item"_a, nb::kw_only(), "color"_a = nb::none(), "fill_color"_a = nb::none(),
                 "baseline"_a = nb::none(), "filled"_a = nb::none(), "cycle_colors"_a = nb::none())
            .def("set_waterfall_colors",
                 [get](T& self, Item item, const std::vector<tcplot::SrgbColor>& colors) {
                     std::vector<tc_visual_color4f> rgba;
                     rgba.reserve(colors.size());
                     for (const auto& color : colors)
                         rgba.push_back(channels(color));
                     return get(self).set_waterfall_colors(item, rgba);
                 }, "item"_a, "colors"_a);
    }
} // namespace tcplot_bindings

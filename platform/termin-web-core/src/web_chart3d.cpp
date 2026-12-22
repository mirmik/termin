#include "web_chart3d.hpp"
#include "web_chart_bridge.hpp"
#include "web_graphics_assets.hpp"

#include <emscripten/emscripten.h>
#include <limits>
#include <stdexcept>

namespace termin::web {

    WebChart3D::WebChart3D(tgfx::GraphicsHost& host, const char* x_label, const char* y_label, const char* z_label)
        : host_(default_font_path, host),
          chart_(tc_retained_chart3d_create(&host_), &tc_retained_chart3d_destroy) {
        if (!chart_ || !tc_retained_chart3d_set_msaa_samples(chart(), 1)) {
            throw std::runtime_error("could not initialize retained 3D chart");
        }
        tc_retained_chart3d_set_axis_labels(chart(), x_label, y_label, z_label);
    }

    bool WebChart3D::replace(Mode mode, bool fit, auto add, auto update) {
        if (mode_ == mode) {
            if (!update())
                return false;
            if (fit)
                tc_retained_chart3d_fit_camera(chart());
            return true;
        }

        // Adding and removing items automatically refits the native camera.
        // Keep the old item until the new one has passed native validation.
        tc_orbit_camera3d_state camera{};
        if (!tc_retained_chart3d_get_camera(chart(), &camera))
            return false;
        const auto next = add();
        if (!tc_retained_chart3d_item_is_valid(chart(), next))
            return false;
        if (mode_ != Mode::Empty && !tc_retained_chart3d_destroy_item(chart(), item_)) {
            tc_retained_chart3d_destroy_item(chart(), next);
            tc_retained_chart3d_set_camera(chart(), &camera);
            return false;
        }
        item_ = next;
        mode_ = mode;
        return fit || tc_retained_chart3d_set_camera(chart(), &camera);
    }

    bool WebChart3D::set_surface(
        const double* x, const double* y, const double* z, uint32_t rows, uint32_t columns, bool fit) {
        if (!x || !y || !z || rows < 2 || columns < 2 ||
            rows > std::numeric_limits<size_t>::max() / sizeof(double) / columns)
            return false;
        return replace(
            Mode::Surface,
            fit,
            [&] { return tc_retained_chart3d_add_surface(chart(), x, y, z, rows, columns, nullptr); },
            [&] { return tc_retained_chart3d_surface_set_data(chart(), item_, x, y, z, rows, columns); });
    }

    bool WebChart3D::set_mesh(const tc_plot_grid_view* grid, const char* json, bool fit) {
        auto style = tc_plot_mesh_default_style3d();
        if (mode_ == Mode::Mesh && !tc_retained_chart3d_surface_get_style(chart(), item_, &style))
            return false;
        if (json) {
            const auto options = tc::json::parse(json);
            const ChartOptions fields(options.view());
            fields.positive_integer("rowStep", style.surface_grid_row_step);
            fields.positive_integer("columnStep", style.surface_grid_col_step);
            uint32_t hidden = style.wireframe == TC_PLOT_SURFACE3D_MESH_HIDDEN;
            fields.flag("hiddenLines", hidden);
            style.wireframe = hidden ? TC_PLOT_SURFACE3D_MESH_HIDDEN : TC_PLOT_SURFACE3D_MESH;
            if (fields.values["color"]) {
                tc_visual_color4f color{};
                fields.color("color", color);
                style.color_r = color.r;
                style.color_g = color.g;
                style.color_b = color.b;
                style.color_a = color.a;
                style.colormap = TC_PLOT_COLORMAP3D_SOLID;
            }
        }
        if (!grid)
            return mode_ == Mode::Mesh && tc_retained_chart3d_surface_set_style(chart(), item_, &style);
        return replace(
            Mode::Mesh,
            fit,
            [&] { return tc_retained_chart3d_add_mesh(chart(), grid, &style); },
            [&] {
                return tc_retained_chart3d_surface_set_grid_data(chart(), item_, grid) &&
                       (!json || tc_retained_chart3d_surface_set_style(chart(), item_, &style));
            });
    }

    bool WebChart3D::set_waterfall(const tc_plot_grid_view* grid,
                                   const tc_plot_profile_selection* selection,
                                   const char* json,
                                   bool fit) {
        auto style = tc_plot_waterfall_default_style3d();
        if (mode_ == Mode::Waterfall && !tc_retained_chart3d_waterfall_get_style(chart(), item_, &style))
            return false;
        if (json) {
            const auto options = tc::json::parse(json);
            const ChartOptions fields(options.view());
            fields.color("color", style.color);
            if (fields.values["color"])
                style.cycle_colors = 0;
            fields.flag("cycleColors", style.cycle_colors);
            fields.color("fillColor", style.fill_color);
            fields.flag("filled", style.filled);
            fields.number("baseline", style.baseline);
            if (std::abs(style.baseline) > std::numeric_limits<float>::max())
                throw std::invalid_argument("waterfall baseline exceeds the GPU coordinate range");
        }
        if (!grid)
            return mode_ == Mode::Waterfall && tc_retained_chart3d_waterfall_set_style(chart(), item_, &style);
        return replace(
            Mode::Waterfall,
            fit,
            [&] { return tc_retained_chart3d_add_waterfall(chart(), grid, selection, &style); },
            [&] {
                return tc_retained_chart3d_waterfall_set_data(chart(), item_, grid, selection) &&
                       (!json || tc_retained_chart3d_waterfall_set_style(chart(), item_, &style));
            });
    }

    bool WebChart3D::select_profiles(const tc_plot_profile_selection& selection) {
        return mode_ == Mode::Waterfall && tc_retained_chart3d_waterfall_set_selection(chart(), item_, &selection);
    }

} // namespace termin::web

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart3d_set_mesh(const double* x,
                                                                size_t columns,
                                                                const double* y,
                                                                size_t rows,
                                                                const double* z,
                                                                size_t count,
                                                                const char* style,
                                                                int fit) {
    return termin::web::chart_operation("invalid mesh grid or style", [&] {
        auto* chart = termin::web::web_chart3d();
        const tc_plot_grid_view grid{x, columns, y, rows, z, count};
        return chart && chart->set_mesh(&grid, style, fit);
    });
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart3d_set_waterfall(const double* x,
                                                                     size_t columns,
                                                                     const double* y,
                                                                     size_t rows,
                                                                     const double* z,
                                                                     size_t count,
                                                                     uint32_t axis,
                                                                     uint32_t step,
                                                                     const uint32_t* indices,
                                                                     size_t index_count,
                                                                     const double* coordinates,
                                                                     size_t coordinate_count,
                                                                     int select,
                                                                     const char* style,
                                                                     int fit) {
    return termin::web::chart_operation("invalid waterfall grid, profile selection or style", [&] {
        auto* chart = termin::web::web_chart3d();
        const tc_plot_grid_view grid{x, columns, y, rows, z, count};
        const tc_plot_profile_selection selection{axis, step, indices, index_count, coordinates, coordinate_count};
        return chart && chart->set_waterfall(&grid, select ? &selection : nullptr, style, fit);
    });
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart3d_select_profiles(uint32_t axis,
                                                                       uint32_t step,
                                                                       const uint32_t* indices,
                                                                       size_t index_count,
                                                                       const double* coordinates,
                                                                       size_t coordinate_count) {
    return termin::web::chart_operation("invalid waterfall profile selection", [&] {
        auto* chart = termin::web::web_chart3d();
        return chart && chart->select_profiles({axis, step, indices, index_count, coordinates, coordinate_count});
    });
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart3d_set_style(int waterfall, const char* style) {
    return termin::web::chart_operation("expected a matching mesh or waterfall chart", [&] {
        auto* chart = termin::web::web_chart3d();
        return chart && style &&
               (waterfall ? chart->set_waterfall(nullptr, nullptr, style, false)
                          : chart->set_mesh(nullptr, style, false));
    });
}

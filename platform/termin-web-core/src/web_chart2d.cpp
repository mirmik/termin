#include "web_chart2d.hpp"
#include "web_chart_bridge.hpp"
#include "web_graphics_assets.hpp"

#include <emscripten/emscripten.h>
#include <tcplot/scientific_series2d.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <string_view>

namespace termin::web {

    WebChart2D::WebChart2D(tgfx::GraphicsHost& host,
                           tc_plot_rect2d viewport,
                           float scale,
                           const char* title,
                           const char* x_label,
                           const char* y_label,
                           const char* series_name)
        : host_(default_font_path, host),
          chart_(tc_retained_chart2d_create(&host_, viewport, {0, 1, 0, 1}, "ui://default-font", scale, nullptr),
                 &tc_retained_chart2d_destroy),
          renderer_(nullptr, &tc_retained_scene_renderer2d_destroy),
          series_name_(series_name ? series_name : "") {
        if (!chart_ || !tc_retained_chart2d_set_title(chart(), title) ||
            !tc_retained_chart2d_set_x_axis_label(chart(), x_label) ||
            !tc_retained_chart2d_set_y_axis_label(chart(), y_label)) {
            throw std::runtime_error("could not initialize chart axes");
        }
        renderer_.reset(tc_retained_scene_renderer2d_create(&host_, tc_retained_chart2d_scene(chart())));
        if (!renderer_) {
            throw std::runtime_error("could not initialize retained scene renderer");
        }
    }

    bool WebChart2D::set_data(const double* x, const double* y, size_t count, bool fit) {
        // A dormant Cartesian line would prevent the first polar series.
        const bool exists = tc_retained_chart2d_series_is_valid(chart(), line_);
        if (!count)
            return !exists || tc_retained_chart2d_remove_semantic_series(chart(), line_);
        if (!exists) {
            const tc_plot_line_style_state2d style{
                {0.06f, 0.82f, 0.66f, 1}, 2, TC_PLOT_LINE_STYLE_SOLID_2D, 8, 5, TC_PLOT_COLORMAP_SOLID_2D, false, 0, 1};
            line_ = tc_retained_chart2d_add_named_line(
                chart(), series_name_.c_str(), !series_name_.empty(), x, y, nullptr, count, style);
            if (!tc_retained_chart2d_series_is_valid(chart(), line_))
                return false;
        } else {
            tc_chart_series_snapshot2d snapshot{};
            if (!tc_retained_chart2d_series_snapshot(chart(), line_, &snapshot) ||
                !tc_plot_line_series_item2d_set_data(
                    tc_retained_chart2d_scene(chart()), snapshot.item, x, y, nullptr, count))
                return false;
        }
        return !fit || tc_retained_chart2d_fit(chart(), 0.05);
    }

    bool WebChart2D::render(uint32_t target, int width, int height) {
        return tc_retained_scene_renderer2d_render_to(renderer_.get(), target, width, height);
    }

} // namespace termin::web

namespace {

    using termin::web::chart_operation;
    using termin::web::ChartOptions;
    using Series = tc_chart_series_handle2d;
    // JS holds the exact native token as an opaque byte array. It never has
    // to convert a 64-bit chart ID to a Number or maintain another ID table.
    static_assert(sizeof(Series) == 16);

    tc_retained_chart2d* current_chart() {
        auto* web = termin::web::web_chart2d();
        if (!web)
            throw std::runtime_error("2D chart is not initialized");
        return web->chart();
    }

    void patch(const ChartOptions& fields, tc_plot_polar_style2d& style) {
        fields.color("color", style.color);
        fields.color("markerColor", style.marker_color);
        fields.number("width", style.width_px);
        fields.number("markerSize", style.marker_px);
        fields.flag("closed", style.closed);
    }

    void patch(const ChartOptions& fields, tc_plot_histogram_style2d& style) {
        fields.color("fill", style.fill);
        fields.color("outline", style.outline);
        fields.number("width", style.width_px);
    }

    void patch(const ChartOptions& fields, tc_plot_stem_style2d& style) {
        fields.number("baseline", style.baseline);
        fields.color("color", style.color);
        fields.color("markerColor", style.marker_color);
        fields.color("baselineColor", style.baseline_color);
        fields.number("width", style.width_px);
        fields.number("markerSize", style.marker_px);
        fields.number("baselineWidth", style.baseline_width_px);
    }

    void patch(const ChartOptions& fields, tc_plot_errorbar_style2d& style) {
        fields.color("color", style.color);
        fields.color("markerColor", style.marker_color);
        fields.color("lineColor", style.line_color);
        fields.number("width", style.width_px);
        fields.number("markerSize", style.marker_px);
        fields.number("capSize", style.cap_px);
        fields.number("lineWidth", style.line_width_px);
    }

    void patch(const ChartOptions& fields, tc_plot_cross_sections_style2d& style) {
        fields.number("width", style.width_px);
    }

    void patch(const ChartOptions& fields, tc_plot_contour_style2d& style) {
        fields.color("color", style.color);
        fields.number("width", style.width_px);
        fields.flag("labels", style.labels);
        fields.positive_integer("precision", style.precision);
        if (fields.values["color"])
            style.colormap = TC_PLOT_COLORMAP_SOLID_2D;
        if (const auto palette = fields.values["colormap"]) {
            constexpr std::array<std::string_view, 6> names{
                "jet", "viridis", "plasma", "grayscale", "coolWarm", "solid"};
            const auto found = std::find(names.begin(), names.end(), palette.as_c_str());
            if (found == names.end())
                throw std::invalid_argument("invalid contour colormap");
            style.colormap = static_cast<uint32_t>(found - names.begin());
        }
    }

    // A non-null options object marks creation. A data replacement always
    // verifies the complete old token, even when its slot has been recycled.
    int write_series(Series* id, const char* json, int fit, const auto& data, auto style, auto add, auto update) {
        return chart_operation("invalid scientific series data or options", [&] {
            auto* chart = current_chart();
            if (!id)
                return false;
            if (json) {
                const auto options = tc::json::parse(json);
                const auto name = options["name"];
                const auto legend = options["legend"];
                if (!name.is_string() || !legend.is_bool())
                    throw std::invalid_argument("expected a series name and legend flag");
                patch(ChartOptions(options["style"]), style);
                *id = add(chart, name.as_c_str(), legend.as_bool(), &data, &style);
                if (!tc_retained_chart2d_series_is_valid(chart, *id))
                    return false;
            } else if (!update(chart, *id, &data)) {
                return false;
            }
            if (fit && !tc_retained_chart2d_fit(chart, 0.05)) {
                if (json)
                    tc_retained_chart2d_remove_semantic_series(chart, *id);
                return false;
            }
            return true;
        });
    }

} // namespace

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_polar(Series* id,
                                                             const char* options,
                                                             int fit,
                                                             const double* angles,
                                                             const double* radii,
                                                             size_t count,
                                                             uint32_t degrees) {
    const tc_plot_polar_data2d data{{angles, radii, count}, degrees};
    return write_series(id,
                        options,
                        fit,
                        data,
                        tc_plot_polar_default_style2d(),
                        tc_retained_chart2d_add_polar,
                        tc_retained_chart2d_polar_set_data);
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_histogram(Series* id,
                                                                 const char* options,
                                                                 int fit,
                                                                 const double* samples,
                                                                 size_t sample_count,
                                                                 const double* edges,
                                                                 size_t edge_count,
                                                                 const uint64_t* counts,
                                                                 size_t count,
                                                                 size_t bins,
                                                                 double min,
                                                                 double max,
                                                                 uint32_t use_range,
                                                                 uint32_t normalization) {
    const tc_plot_histogram_data2d data{
        {samples, sample_count}, {edges, edge_count}, counts, count, bins, min, max, use_range, normalization};
    return write_series(id,
                        options,
                        fit,
                        data,
                        tc_plot_histogram_default_style2d(),
                        tc_retained_chart2d_add_histogram,
                        tc_retained_chart2d_histogram_set_data);
}

extern "C" EMSCRIPTEN_KEEPALIVE int
termin_web_chart2d_stem(Series* id, const char* options, int fit, const double* x, const double* y, size_t count) {
    const tc_plot_stem_data2d data{x, y, count};
    return write_series(id,
                        options,
                        fit,
                        data,
                        tc_plot_stem_default_style2d(),
                        tc_retained_chart2d_add_stem,
                        tc_retained_chart2d_stem_set_data);
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_errorbar(Series* id,
                                                                const char* options,
                                                                int fit,
                                                                const double* x,
                                                                const double* y,
                                                                size_t count,
                                                                const double* xm,
                                                                size_t nxm,
                                                                const double* xp,
                                                                size_t nxp,
                                                                const double* ym,
                                                                size_t nym,
                                                                const double* yp,
                                                                size_t nyp) {
    const tc_plot_errorbar_data2d data{{x, y, count}, {xm, nxm}, {xp, nxp}, {ym, nym}, {yp, nyp}};
    return write_series(id,
                        options,
                        fit,
                        data,
                        tc_plot_errorbar_default_style2d(),
                        tc_retained_chart2d_add_errorbar,
                        tc_retained_chart2d_errorbar_set_data);
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_cross_sections(Series* id,
                                                                      const char* options,
                                                                      int fit,
                                                                      const double* x,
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
                                                                      size_t coordinate_count) {
    const tc_plot_cross_sections_data2d data{{x, columns, y, rows, z, count},
                                             {axis, step, indices, index_count, coordinates, coordinate_count}};
    return write_series(id,
                        options,
                        fit,
                        data,
                        tc_plot_cross_sections_default_style2d(),
                        tc_retained_chart2d_add_cross_sections,
                        tc_retained_chart2d_cross_sections_set_data);
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_contour(Series* id,
                                                               const char* options,
                                                               int fit,
                                                               const double* x,
                                                               size_t columns,
                                                               const double* y,
                                                               size_t rows,
                                                               const double* z,
                                                               size_t count,
                                                               const double* levels,
                                                               size_t size,
                                                               size_t level_count) {
    const tc_plot_contour_data2d data{{x, columns, y, rows, z, count}, {levels, size}, level_count};
    return write_series(id,
                        options,
                        fit,
                        data,
                        tc_plot_contour_default_style2d(),
                        tc_retained_chart2d_add_contour,
                        tc_retained_chart2d_contour_set_data);
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_set_style(const Series* id, const char* json) {
    return chart_operation("invalid scientific series style or handle", [&] {
        auto* chart = current_chart();
        tc_chart_series_snapshot2d snapshot{};
        if (!id || !json || !tc_retained_chart2d_series_snapshot(chart, *id, &snapshot))
            return false;
        const auto options = tc::json::parse(json);
        auto apply = [&](auto style, auto get, auto set) {
            if (!get(chart, *id, &style))
                return false;
            patch(ChartOptions(options.view()), style);
            return set(chart, *id, &style);
        };
        switch (snapshot.kind) {
        case TC_CHART_SERIES_POLAR_2D:
            return apply(
                tc_plot_polar_style2d{}, tc_retained_chart2d_polar_get_style, tc_retained_chart2d_polar_set_style);
        case TC_CHART_SERIES_HISTOGRAM_2D:
            return apply(tc_plot_histogram_style2d{},
                         tc_retained_chart2d_histogram_get_style,
                         tc_retained_chart2d_histogram_set_style);
        case TC_CHART_SERIES_STEM_2D:
            return apply(
                tc_plot_stem_style2d{}, tc_retained_chart2d_stem_get_style, tc_retained_chart2d_stem_set_style);
        case TC_CHART_SERIES_ERRORBAR_2D:
            return apply(tc_plot_errorbar_style2d{},
                         tc_retained_chart2d_errorbar_get_style,
                         tc_retained_chart2d_errorbar_set_style);
        case TC_CHART_SERIES_CROSS_SECTIONS_2D:
            return apply(tc_plot_cross_sections_style2d{},
                         tc_retained_chart2d_cross_sections_get_style,
                         tc_retained_chart2d_cross_sections_set_style);
        case TC_CHART_SERIES_CONTOUR_2D:
            return apply(tc_plot_contour_style2d{},
                         tc_retained_chart2d_contour_get_style,
                         tc_retained_chart2d_contour_set_style);
        default:
            return false;
        }
    });
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_set_axis_labels(const char* x, const char* y) {
    return chart_operation("could not update the chart axis labels", [&] {
        auto* chart = current_chart();
        return x && y && tc_retained_chart2d_set_x_axis_label(chart, x) &&
               tc_retained_chart2d_set_y_axis_label(chart, y);
    });
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_remove_series(const Series* id) {
    return chart_operation("invalid scientific series handle",
                           [&] { return id && tc_retained_chart2d_remove_semantic_series(current_chart(), *id); });
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_set_visible(const Series* id, int visible) {
    return chart_operation("invalid scientific series handle",
                           [&] { return id && tc_retained_chart2d_series_set_visible(current_chart(), *id, visible); });
}

extern "C" EMSCRIPTEN_KEEPALIVE int
termin_web_chart2d_nearest(const Series* id, float x, float y, float radius, double* out) {
    bool found = false;
    const auto success = chart_operation("invalid scientific series query", [&] {
        auto* chart = current_chart();
        if (!id || !out || !tc_retained_chart2d_series_is_valid(chart, *id))
            return false;
        tc_plot_scientific_hit2d hit{};
        found = tc_retained_chart2d_scientific_nearest(chart, *id, x, y, radius, &hit);
        if (found) {
            out[0] = hit.index;
            out[1] = hit.part;
            out[2] = hit.x;
            out[3] = hit.y;
            out[4] = hit.x_min;
            out[5] = hit.x_max;
            out[6] = hit.y_min;
            out[7] = hit.y_max;
            out[8] = hit.coordinate;
            out[9] = hit.distance_px;
            // Preserve all 64 bits, including counts that JS Numbers cannot represent.
            std::memcpy(out + 10, &hit.count, sizeof(hit.count));
        }
        return true;
    });
    return success ? static_cast<int>(found) : -1;
}

namespace {

    // Zero is a valid result for automatic contours of a constant field.
    int query_series(const Series* id, tc_chart_series_kind2d kind, auto copy) {
        int count = 0;
        const auto success = chart_operation("invalid scientific series query", [&] {
            auto* chart = current_chart();
            tc_chart_series_snapshot2d snapshot{};
            if (!id || !tc_retained_chart2d_series_snapshot(chart, *id, &snapshot) || snapshot.kind != kind)
                return false;
            count = static_cast<int>(copy(chart, *id));
            return count >= 0;
        });
        return success ? count : -1;
    }

} // namespace

extern "C" EMSCRIPTEN_KEEPALIVE int
termin_web_chart2d_histogram_bins(const Series* id, tc_plot_histogram_bin2d* out, size_t capacity) {
    static_assert(sizeof(tc_plot_histogram_bin2d) == 32 && offsetof(tc_plot_histogram_bin2d, count) == 24);
    return query_series(id, TC_CHART_SERIES_HISTOGRAM_2D, [&](auto* chart, Series series) {
        return tc_retained_chart2d_histogram_bins(chart, series, out, capacity);
    });
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_contour_levels(const Series* id, double* out, size_t capacity) {
    return query_series(id, TC_CHART_SERIES_CONTOUR_2D, [&](auto* chart, Series series) {
        return tc_retained_chart2d_contour_levels(chart, series, out, capacity);
    });
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_profile_count(const Series* id) {
    return query_series(id, TC_CHART_SERIES_CROSS_SECTIONS_2D, [](auto* chart, Series series) {
        return tc_retained_chart2d_profile_count(chart, series);
    });
}

extern "C" EMSCRIPTEN_KEEPALIVE int
termin_web_chart2d_profile(const Series* id, size_t index, double* out, size_t capacity) {
    return query_series(id, TC_CHART_SERIES_CROSS_SECTIONS_2D, [&](auto* chart, Series series) {
        if (index >= tc_retained_chart2d_profile_count(chart, series))
            throw std::invalid_argument("profile index is out of bounds");
        return tc_retained_chart2d_profile_copy(
            chart, series, index, out, out ? out + 1 : nullptr, out ? out + 1 + capacity : nullptr, capacity);
    });
}

extern "C" EMSCRIPTEN_KEEPALIVE int
termin_web_chart2d_set_profile_style(const Series* id, size_t index, const char* json) {
    return chart_operation("invalid cross-section style or profile index", [&] {
        auto* chart = current_chart();
        tc_plot_profile_style2d style{};
        if (!id || !json || !tc_retained_chart2d_profile_get_style(chart, *id, index, &style))
            return false;
        const auto options = tc::json::parse(json);
        const ChartOptions fields(options.view());
        fields.color("color", style.color);
        fields.flag("visible", style.visible);
        const auto name = options["name"];
        if (name && !name.is_string())
            throw std::invalid_argument("profile name must be a string");
        return tc_retained_chart2d_profile_set_style(chart, *id, index, name.as_c_str(nullptr), &style);
    });
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_set_polar_axes(double r_min,
                                                                      double r_max,
                                                                      double zero,
                                                                      uint32_t clockwise,
                                                                      uint32_t degrees,
                                                                      uint32_t angular_ticks,
                                                                      uint32_t radial_ticks) {
    return chart_operation("invalid polar axes", [&] {
        const tc_plot_polar_axes2d axes{r_min, r_max, zero, clockwise, degrees, angular_ticks, radial_ticks};
        return tc_retained_chart2d_set_polar_axes(current_chart(), &axes);
    });
}

extern "C" EMSCRIPTEN_KEEPALIVE int termin_web_chart2d_polar_axes(double* out) {
    return chart_operation("could not read polar axes", [&] {
        tc_plot_polar_axes2d axes{};
        if (!out || !tc_retained_chart2d_get_polar_axes(current_chart(), &axes))
            return false;
        out[0] = axes.radial_min;
        out[1] = axes.radial_max;
        out[2] = axes.zero_angle_rad;
        out[3] = axes.clockwise;
        out[4] = axes.labels_in_degrees;
        out[5] = axes.angular_ticks;
        out[6] = axes.radial_ticks;
        return true;
    });
}

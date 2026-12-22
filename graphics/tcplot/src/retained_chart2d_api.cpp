#include "retained_chart2d_internal.hpp"

#include "tcplot/gpu_host.hpp"
#include <tcbase/tc_log.hpp>

#include <algorithm>
#include <cstring>
#include <exception>
#include <span>
#include <stdexcept>
#include <utility>

namespace {

    tc_chart_series_handle2d invalid_series() {
        return {0, UINT32_MAX, 0};
    }

    tc_chart2d_theme default_theme() {
        return {
            {0.08f, 0.09f, 0.11f, 1.0f},
            {0.12f, 0.13f, 0.16f, 1.0f},
            {0.88f, 0.89f, 0.92f, 1.0f},
            {0.65f, 0.67f, 0.72f, 1.0f},
            {0.35f, 0.37f, 0.42f, 0.55f, 1.0f},
            1.0f,
            12.0f,
            16.0f,
            5.0f,
            6.0f,
            10.0f,
            80.0f,
            50.0f,
        };
    }

    template <typename Result, typename Function>
    Result logged(const char* operation, Result failure, Function&& function) {
        try {
            return function();
        } catch (const std::exception& error) {
            tc::Log::error("RetainedChart2D: %s failed: %s", operation, error.what());
        } catch (...) {
            tc::Log::error("RetainedChart2D: %s failed with unknown error", operation);
        }
        return failure;
    }

} // namespace

struct tc_retained_chart2d {
    tcplot::detail::RetainedChart2D value;

    tc_retained_chart2d(tcplot::GpuHost& host,
                        tc_visual_scene_handle scene,
                        bool owns_scene,
                        tc_plot_rect2d viewport,
                        tc_plot_range2d range,
                        std::string font_uri,
                        float pixel_scale,
                        tc_chart2d_theme theme)
        : value(host, scene, owns_scene, viewport, range, std::move(font_uri), pixel_scale, theme) {}
};

namespace {
    template <class T> size_t copy_plot_values(std::span<const T> input, T* out, size_t capacity) {
        if (!out && !capacity)
            return input.size();
        if (!out || capacity < input.size())
            throw std::invalid_argument("series output buffer is too small");
        std::copy(input.begin(), input.end(), out);
        return input.size();
    }
} // namespace

extern "C" {

tc_chart2d_theme tc_retained_chart2d_default_theme(void) {
    return default_theme();
}

tc_retained_chart2d* tc_retained_chart2d_create(void* gpu_host,
                                                tc_plot_rect2d viewport,
                                                tc_plot_range2d range,
                                                const char* font_uri,
                                                float pixel_scale,
                                                const tc_chart2d_theme* theme) {
    if (!gpu_host) {
        tc::Log::error("RetainedChart2D: create requires a live GpuHost");
        return nullptr;
    }
    tc_visual_scene_handle scene = tc_visual_scene_create();
    if (!tc_visual_scene_is_valid(scene))
        return nullptr;
    tc_retained_chart2d* result = logged("create", static_cast<tc_retained_chart2d*>(nullptr), [&] {
        return new tc_retained_chart2d(*static_cast<tcplot::GpuHost*>(gpu_host),
                                       scene,
                                       true,
                                       viewport,
                                       range,
                                       font_uri ? font_uri : "",
                                       pixel_scale,
                                       theme ? *theme : default_theme());
    });
    if (!result && tc_visual_scene_is_valid(scene))
        tc_visual_scene_destroy(scene);
    return result;
}

tc_retained_chart2d* tc_retained_chart2d_create_in_scene(void* gpu_host,
                                                         tc_visual_scene_handle scene,
                                                         tc_plot_rect2d viewport,
                                                         tc_plot_range2d range,
                                                         const char* font_uri,
                                                         float pixel_scale,
                                                         const tc_chart2d_theme* theme) {
    if (!gpu_host) {
        tc::Log::error("RetainedChart2D: create_in_scene requires a live GpuHost");
        return nullptr;
    }
    return logged("create_in_scene", static_cast<tc_retained_chart2d*>(nullptr), [&] {
        return new tc_retained_chart2d(*static_cast<tcplot::GpuHost*>(gpu_host),
                                       scene,
                                       false,
                                       viewport,
                                       range,
                                       font_uri ? font_uri : "",
                                       pixel_scale,
                                       theme ? *theme : default_theme());
    });
}

void tc_retained_chart2d_destroy(tc_retained_chart2d* chart) {
    delete chart;
}

tc_visual_scene_handle tc_retained_chart2d_scene(const tc_retained_chart2d* chart) {
    return chart ? chart->value.scene() : tc_visual_scene_handle{};
}

tc_plot_projection_handle2d tc_retained_chart2d_projection(const tc_retained_chart2d* chart) {
    return chart ? chart->value.projection() : tc_plot_projection_handle2d_invalid();
}

tc_graphic_item_handle tc_retained_chart2d_part_handle(const tc_retained_chart2d* chart, tc_chart2d_part part) {
    return chart ? chart->value.part(part) : tc_graphic_item_handle_invalid();
}

bool tc_retained_chart2d_layout(const tc_retained_chart2d* chart, tc_chart2d_layout* out_layout) {
    if (!chart || !out_layout)
        return false;
    *out_layout = chart->value.layout();
    return true;
}

bool tc_retained_chart2d_range(const tc_retained_chart2d* chart, tc_plot_range2d* out_range) {
    if (!chart || !out_range)
        return false;
    *out_range = chart->value.range();
    return true;
}

bool tc_retained_chart2d_theme(const tc_retained_chart2d* chart, tc_chart2d_theme* out_theme) {
    if (!chart || !out_theme)
        return false;
    *out_theme = chart->value.theme();
    return true;
}

bool tc_retained_chart2d_set_viewport(tc_retained_chart2d* chart, tc_plot_rect2d viewport, float pixel_scale) {
    return chart && logged("set_viewport", false, [&] {
               chart->value.set_viewport(viewport, pixel_scale);
               return true;
           });
}

bool tc_retained_chart2d_set_range(tc_retained_chart2d* chart, tc_plot_range2d range) {
    return chart && logged("set_range", false, [&] {
               chart->value.set_range(range);
               return true;
           });
}

bool tc_retained_chart2d_y_axis_range(const tc_retained_chart2d* chart,
                                      tc_chart_y_axis2d axis,
                                      double* out_min,
                                      double* out_max) {
    return chart && out_min && out_max && logged("y_axis_range", false, [&] {
               const auto [minimum, maximum] = chart->value.y_axis_range(axis);
               *out_min = minimum;
               *out_max = maximum;
               return true;
           });
}

bool tc_retained_chart2d_set_y_axis_range(tc_retained_chart2d* chart,
                                          tc_chart_y_axis2d axis,
                                          double minimum,
                                          double maximum) {
    return chart && logged("set_y_axis_range", false, [&] {
               chart->value.set_y_axis_range(axis, minimum, maximum);
               return true;
           });
}

bool tc_retained_chart2d_set_x_range(tc_retained_chart2d* chart, double x_min, double x_max) {
    return chart && logged("set_x_range", false, [&] {
               chart->value.set_x_range(x_min, x_max);
               return true;
           });
}

bool tc_retained_chart2d_set_frame(tc_retained_chart2d* chart,
                                   tc_plot_rect2d viewport,
                                   float pixel_scale,
                                   tc_plot_range2d range) {
    return chart && logged("set_frame", false, [&] {
               chart->value.set_frame(viewport, pixel_scale, range);
               return true;
           });
}

bool tc_retained_chart2d_fit(tc_retained_chart2d* chart, double padding_fraction) {
    return chart && logged("fit", false, [&] {
               chart->value.fit(padding_fraction, true, true);
               return true;
           });
}

bool tc_retained_chart2d_fit_x(tc_retained_chart2d* chart, double padding_fraction) {
    return chart && logged("fit_x", false, [&] {
               chart->value.fit(padding_fraction, true, false);
               return true;
           });
}

bool tc_retained_chart2d_fit_y(tc_retained_chart2d* chart, double padding_fraction) {
    return chart && logged("fit_y", false, [&] {
               chart->value.fit(padding_fraction, false, true);
               return true;
           });
}

bool tc_retained_chart2d_pointer_down(tc_retained_chart2d* chart, float x, float y, int button) {
    return chart && logged("pointer_down", false, [&] { return chart->value.pointer_down(x, y, button); });
}

bool tc_retained_chart2d_pointer_move(tc_retained_chart2d* chart, float x, float y) {
    return chart && logged("pointer_move", false, [&] { return chart->value.pointer_move(x, y); });
}

bool tc_retained_chart2d_pointer_up(tc_retained_chart2d* chart, float, float, int button) {
    return chart && logged("pointer_up", false, [&] { return chart->value.pointer_up(button); });
}

bool tc_retained_chart2d_wheel(tc_retained_chart2d* chart, float x, float y, float steps, bool x_only) {
    return chart && logged("wheel", false, [&] { return chart->value.wheel(x, y, steps, x_only); });
}

void tc_retained_chart2d_cancel_interaction(tc_retained_chart2d* chart) {
    if (chart)
        chart->value.cancel_interaction();
}

bool tc_retained_chart2d_set_theme(tc_retained_chart2d* chart, const tc_chart2d_theme* theme) {
    return chart && theme && logged("set_theme", false, [&] {
               chart->value.set_theme(*theme);
               return true;
           });
}

bool tc_retained_chart2d_set_title(tc_retained_chart2d* chart, const char* utf8) {
    return chart && logged("set_title", false, [&] {
               chart->value.set_title(utf8 ? utf8 : "");
               return true;
           });
}

bool tc_retained_chart2d_set_x_axis_label(tc_retained_chart2d* chart, const char* utf8) {
    return chart && logged("set_x_axis_label", false, [&] {
               chart->value.set_x_label(utf8 ? utf8 : "");
               return true;
           });
}

bool tc_retained_chart2d_set_y_axis_label(tc_retained_chart2d* chart, const char* utf8) {
    return chart && logged("set_y_axis_label", false, [&] {
               chart->value.set_y_label(utf8 ? utf8 : "");
               return true;
           });
}

bool tc_retained_chart2d_set_right_y_axis_label(tc_retained_chart2d* chart, const char* utf8) {
    return chart && logged("set_right_y_axis_label", false, [&] {
               chart->value.set_right_y_label(utf8 ? utf8 : "");
               return true;
           });
}

bool tc_retained_chart2d_replace_part(tc_retained_chart2d* chart,
                                      tc_chart2d_part part,
                                      tc_graphic_item_handle replacement) {
    return chart && logged("replace_part", false, [&] { return chart->value.replace_part(part, replacement); });
}

bool tc_retained_chart2d_remove_part(tc_retained_chart2d* chart, tc_chart2d_part part) {
    return chart && logged("remove_part", false, [&] { return chart->value.remove_part(part); });
}

tc_graphic_item_handle tc_retained_chart2d_add_line(tc_retained_chart2d* chart,
                                                    const double* x,
                                                    const double* y,
                                                    const double* scalar,
                                                    size_t point_count,
                                                    tc_plot_line_style_state2d style) {
    return chart ? logged("add_line",
                          tc_graphic_item_handle_invalid(),
                          [&] { return chart->value.add_line(x, y, scalar, point_count, style); })
                 : tc_graphic_item_handle_invalid();
}

tc_graphic_item_handle tc_retained_chart2d_add_scatter(tc_retained_chart2d* chart,
                                                       const double* x,
                                                       const double* y,
                                                       size_t point_count,
                                                       tc_plot_scatter_style_state2d style) {
    return chart ? logged("add_scatter",
                          tc_graphic_item_handle_invalid(),
                          [&] { return chart->value.add_scatter(x, y, point_count, style); })
                 : tc_graphic_item_handle_invalid();
}

bool tc_retained_chart2d_remove_series(tc_retained_chart2d* chart, tc_graphic_item_handle series) {
    return chart && logged("remove_series", false, [&] { return chart->value.remove_series(series); });
}

tc_chart_series_handle2d tc_retained_chart2d_add_named_line(tc_retained_chart2d* chart,
                                                            const char* name_utf8,
                                                            bool show_in_legend,
                                                            const double* x,
                                                            const double* y,
                                                            const double* scalar,
                                                            size_t point_count,
                                                            tc_plot_line_style_state2d style) {
    return tc_retained_chart2d_add_named_line_on_axis(
        chart, name_utf8, show_in_legend, x, y, scalar, point_count, style, TC_CHART_Y_AXIS_LEFT_2D);
}

tc_chart_series_handle2d tc_retained_chart2d_add_named_line_on_axis(tc_retained_chart2d* chart,
                                                                    const char* name_utf8,
                                                                    bool show_in_legend,
                                                                    const double* x,
                                                                    const double* y,
                                                                    const double* scalar,
                                                                    size_t point_count,
                                                                    tc_plot_line_style_state2d style,
                                                                    tc_chart_y_axis2d axis) {
    return chart ? logged("add_named_line_on_axis",
                          invalid_series(),
                          [&] {
                              return chart->value.add_named_line(
                                  name_utf8 ? name_utf8 : "", show_in_legend, x, y, scalar, point_count, style, axis);
                          })
                 : invalid_series();
}

tc_chart_series_handle2d tc_retained_chart2d_add_named_scatter(tc_retained_chart2d* chart,
                                                               const char* name_utf8,
                                                               bool show_in_legend,
                                                               const double* x,
                                                               const double* y,
                                                               size_t point_count,
                                                               tc_plot_scatter_style_state2d style) {
    return chart ? logged("add_named_scatter",
                          invalid_series(),
                          [&] {
                              return chart->value.add_named_scatter(
                                  name_utf8 ? name_utf8 : "", show_in_legend, x, y, point_count, style);
                          })
                 : invalid_series();
}

bool tc_retained_chart2d_series_is_valid(const tc_retained_chart2d* chart, tc_chart_series_handle2d series) {
    return chart && chart->value.series_valid(series);
}

tc_chart_series_handle2d tc_retained_chart2d_add_named_heatmap(tc_retained_chart2d* chart,
                                                               const char* name_utf8,
                                                               bool show_in_legend,
                                                               const double* values,
                                                               size_t value_count,
                                                               uint32_t rows,
                                                               uint32_t columns,
                                                               tc_plot_range2d bounds,
                                                               tc_plot_heatmap_style2d style) {
    return chart ? logged("add_named_heatmap",
                          invalid_series(),
                          [&] {
                              return chart->value.add_named_heatmap(name_utf8 ? name_utf8 : "",
                                                                    show_in_legend,
                                                                    values,
                                                                    value_count,
                                                                    rows,
                                                                    columns,
                                                                    bounds,
                                                                    style);
                          })
                 : invalid_series();
}

bool tc_retained_chart2d_heatmap_series_set_style(tc_retained_chart2d* chart,
                                                  tc_chart_series_handle2d series,
                                                  tc_plot_heatmap_style2d style) {
    return chart && logged("heatmap_series_set_style", false, [&] {
               return chart->value.set_heatmap_series_style(series, style);
           });
}

bool tc_retained_chart2d_series_snapshot(const tc_retained_chart2d* chart,
                                         tc_chart_series_handle2d series,
                                         tc_chart_series_snapshot2d* out_snapshot) {
    return chart && out_snapshot && chart->value.series_snapshot(series, *out_snapshot);
}

size_t tc_retained_chart2d_series_name_copy(const tc_retained_chart2d* chart,
                                            tc_chart_series_handle2d series,
                                            char* out_utf8,
                                            size_t capacity) {
    if (!chart)
        return 0;
    const std::string* name = chart->value.series_name(series);
    if (!name)
        return 0;
    const size_t required = name->size() + 1;
    if (!out_utf8)
        return required;
    if (capacity < required) {
        tc::Log::error("RetainedChart2D: series_name_copy output is too small");
        return 0;
    }
    std::memcpy(out_utf8, name->c_str(), required);
    return required;
}

bool tc_retained_chart2d_series_set_name(tc_retained_chart2d* chart,
                                         tc_chart_series_handle2d series,
                                         const char* name_utf8) {
    return chart && logged("series_set_name", false, [&] {
               return chart->value.set_series_name(series, name_utf8 ? name_utf8 : "");
           });
}

bool tc_retained_chart2d_series_set_visible(tc_retained_chart2d* chart, tc_chart_series_handle2d series, bool visible) {
    return chart &&
           logged("series_set_visible", false, [&] { return chart->value.set_series_visible(series, visible); });
}

bool tc_retained_chart2d_series_set_legend_visible(tc_retained_chart2d* chart,
                                                   tc_chart_series_handle2d series,
                                                   bool show_in_legend) {
    return chart && logged("series_set_legend_visible", false, [&] {
               return chart->value.set_series_legend_visible(series, show_in_legend);
           });
}

bool tc_retained_chart2d_line_series_set_style(tc_retained_chart2d* chart,
                                               tc_chart_series_handle2d series,
                                               tc_plot_line_style_state2d style) {
    return chart &&
           logged("line_series_set_style", false, [&] { return chart->value.set_line_series_style(series, style); });
}

bool tc_retained_chart2d_scatter_series_set_style(tc_retained_chart2d* chart,
                                                  tc_chart_series_handle2d series,
                                                  tc_plot_scatter_style_state2d style) {
    return chart && logged("scatter_series_set_style", false, [&] {
               return chart->value.set_scatter_series_style(series, style);
           });
}

bool tc_retained_chart2d_remove_semantic_series(tc_retained_chart2d* chart, tc_chart_series_handle2d series) {
    return chart &&
           logged("remove_semantic_series", false, [&] { return chart->value.remove_semantic_series(series); });
}

#define TCPLOT_DEFINE_SCIENTIFIC_SERIES(KIND)                                                                          \
    tc_chart_series_handle2d tc_retained_chart2d_add_##KIND(tc_retained_chart2d* chart,                                \
                                                            const char* name,                                          \
                                                            bool legend,                                               \
                                                            const tc_plot_##KIND##_data2d* data,                       \
                                                            const tc_plot_##KIND##_style2d* style) {                   \
        return logged("add_" #KIND, invalid_series(), [&] {                                                            \
            if (!chart || !data)                                                                                       \
                throw std::invalid_argument("chart and series data are required");                                     \
            return chart->value.add_scientific(                                                                        \
                name ? name : "", legend, *data, style ? *style : tc_plot_##KIND##_default_style2d());                 \
        });                                                                                                            \
    }                                                                                                                  \
    bool tc_retained_chart2d_##KIND##_set_data(                                                                        \
        tc_retained_chart2d* chart, tc_chart_series_handle2d series, const tc_plot_##KIND##_data2d* data) {            \
        return chart && data && logged(#KIND "_set_data", false, [&] {                                                 \
                   return chart->value.update_scientific(series, [&](auto& item) { item.set_data(*data); });           \
               });                                                                                                     \
    }                                                                                                                  \
    bool tc_retained_chart2d_##KIND##_set_style(                                                                       \
        tc_retained_chart2d* chart, tc_chart_series_handle2d series, const tc_plot_##KIND##_style2d* style) {          \
        return chart && style && logged(#KIND "_set_style", false, [&] {                                               \
                   return chart->value.update_scientific(series, [&](auto& item) { item.set_style(*style); });         \
               });                                                                                                     \
    }                                                                                                                  \
    bool tc_retained_chart2d_##KIND##_get_style(                                                                       \
        const tc_retained_chart2d* chart, tc_chart_series_handle2d series, tc_plot_##KIND##_style2d* style) {          \
        return chart && style && logged(#KIND "_get_style", false, [&] {                                               \
                   *style = std::get<tc_plot_##KIND##_style2d>(chart->value.scientific(series).style());               \
                   return true;                                                                                        \
               });                                                                                                     \
    }

TCPLOT_DEFINE_SCIENTIFIC_SERIES(polar)
TCPLOT_DEFINE_SCIENTIFIC_SERIES(histogram)
TCPLOT_DEFINE_SCIENTIFIC_SERIES(stem)
TCPLOT_DEFINE_SCIENTIFIC_SERIES(errorbar)
TCPLOT_DEFINE_SCIENTIFIC_SERIES(cross_sections)
TCPLOT_DEFINE_SCIENTIFIC_SERIES(contour)
#undef TCPLOT_DEFINE_SCIENTIFIC_SERIES

bool tc_retained_chart2d_set_polar_axes(tc_retained_chart2d* chart, const tc_plot_polar_axes2d* axes) {
    return chart && axes && logged("set_polar_axes", false, [&] {
               chart->value.set_polar_axes(*axes);
               return true;
           });
}

bool tc_retained_chart2d_get_polar_axes(const tc_retained_chart2d* chart, tc_plot_polar_axes2d* axes) {
    return chart && axes && logged("get_polar_axes", false, [&] {
               *axes = chart->value.polar_axes();
               return true;
           });
}

bool tc_retained_chart2d_scientific_nearest(const tc_retained_chart2d* chart,
                                            tc_chart_series_handle2d series,
                                            float x,
                                            float y,
                                            float distance,
                                            tc_plot_scientific_hit2d* out) {
    return chart && out && logged("scientific_nearest", false, [&] {
               const auto hit = chart->value.scientific_nearest(series, x, y, distance);
               if (!hit)
                   return false;
               *out = *hit;
               return true;
           });
}

size_t tc_retained_chart2d_histogram_bins(const tc_retained_chart2d* chart,
                                          tc_chart_series_handle2d series,
                                          tc_plot_histogram_bin2d* out,
                                          size_t capacity) {
    return chart ? logged("histogram_bins",
                          size_t{},
                          [&] {
                              return copy_plot_values(chart->value.scientific(series).histogram_bins(), out, capacity);
                          })
                 : 0;
}

size_t tc_retained_chart2d_contour_levels(const tc_retained_chart2d* chart,
                                          tc_chart_series_handle2d series,
                                          double* out,
                                          size_t capacity) {
    return chart ? logged("contour_levels",
                          size_t{},
                          [&] {
                              return copy_plot_values(chart->value.scientific(series).contour_levels(), out, capacity);
                          })
                 : 0;
}

size_t tc_retained_chart2d_profile_count(const tc_retained_chart2d* chart, tc_chart_series_handle2d series) {
    return chart ? logged("profile_count", size_t{}, [&] { return chart->value.scientific(series).profile_count(); })
                 : 0;
}

size_t tc_retained_chart2d_profile_copy(const tc_retained_chart2d* chart,
                                        tc_chart_series_handle2d series,
                                        size_t index,
                                        double* coordinate,
                                        double* x,
                                        double* y,
                                        size_t capacity) {
    return chart ? logged("profile_copy",
                          size_t{},
                          [&] {
                              const auto profile = chart->value.scientific(series).profile(index);
                              if (x || y || capacity) {
                                  if (!x || !y || capacity < profile.x.size())
                                      throw std::invalid_argument(
                                          "profile output requires two sufficiently large buffers");
                                  std::copy(profile.x.begin(), profile.x.end(), x);
                                  std::copy(profile.y.begin(), profile.y.end(), y);
                              }
                              if (coordinate)
                                  *coordinate = profile.coordinate;
                              return profile.x.size();
                          })
                 : 0;
}

size_t tc_retained_chart2d_profile_name_copy(
    const tc_retained_chart2d* chart, tc_chart_series_handle2d series, size_t index, char* out, size_t capacity) {
    return chart ? logged("profile_name_copy",
                          size_t{},
                          [&] {
                              const auto& name = chart->value.scientific(series).profile(index).name;
                              return copy_plot_values(
                                  std::span<const char>{name.c_str(), name.size() + 1}, out, capacity);
                          })
                 : 0;
}

bool tc_retained_chart2d_profile_get_style(const tc_retained_chart2d* chart,
                                           tc_chart_series_handle2d series,
                                           size_t index,
                                           tc_plot_profile_style2d* style) {
    return chart && style && logged("profile_get_style", false, [&] {
               *style = chart->value.scientific(series).profile(index).style;
               return true;
           });
}

bool tc_retained_chart2d_profile_set_style(tc_retained_chart2d* chart,
                                           tc_chart_series_handle2d series,
                                           size_t index,
                                           const char* name,
                                           const tc_plot_profile_style2d* style) {
    return chart && logged("profile_set_style", false, [&] {
               return chart->value.update_scientific(series, [&](auto& item) { item.set_profile(index, name, style); });
           });
}

} // extern "C"

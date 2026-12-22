#pragma once

#include "tcplot/retained_chart2d.h"
#include "tcplot/scientific_data.h"

#ifdef __cplusplus
extern "C" {
#endif

// All views are borrowed until the operation returns. Colors are sRGB.
// Widths and sizes are in logical pixels. A zero width/diameter hides that part.
typedef struct tc_plot_values {
    const double* data;
    size_t count;
} tc_plot_values;

typedef struct tc_plot_xy2d {
    const double* x;
    const double* y;
    size_t count;
} tc_plot_xy2d;

typedef struct tc_plot_polar_axes2d {
    double radial_min;
    double radial_max;
    double zero_angle_rad;
    uint32_t clockwise;
    uint32_t labels_in_degrees;
    uint32_t angular_ticks;
    uint32_t radial_ticks;
} tc_plot_polar_axes2d;

typedef struct tc_plot_polar_data2d {
    tc_plot_xy2d samples; // X = angle, Y = radial value
    uint32_t degrees;
} tc_plot_polar_data2d;

typedef struct tc_plot_polar_style2d {
    tc_plot_color2d color;
    tc_plot_color2d marker_color;
    float width_px;
    float marker_px;
    uint32_t closed;
} tc_plot_polar_style2d;

typedef enum tc_plot_histogram_normalization {
    TC_PLOT_HISTOGRAM_COUNT = 0,
    TC_PLOT_HISTOGRAM_PROBABILITY = 1,
    TC_PLOT_HISTOGRAM_DENSITY = 2,
} tc_plot_histogram_normalization;

// Samples + bins (optional explicit range), samples + edges, or edges +
// counts. For precomputed counts, samples must be empty.
typedef struct tc_plot_histogram_data2d {
    tc_plot_values samples;
    tc_plot_values edges;
    const uint64_t* counts;
    size_t count;
    size_t bins;
    double min;
    double max;
    uint32_t use_range;
    uint32_t normalization;
} tc_plot_histogram_data2d;

typedef struct tc_plot_histogram_style2d {
    tc_plot_color2d fill;
    tc_plot_color2d outline;
    float width_px;
} tc_plot_histogram_style2d;

typedef struct tc_plot_histogram_bin2d {
    double left;
    double right;
    double height;
    uint64_t count;
} tc_plot_histogram_bin2d;

typedef tc_plot_xy2d tc_plot_stem_data2d;
typedef struct tc_plot_stem_style2d {
    double baseline;
    tc_plot_color2d color;
    tc_plot_color2d marker_color;
    tc_plot_color2d baseline_color;
    float width_px;
    float marker_px;
    float baseline_width_px;
} tc_plot_stem_style2d;

// Each error is a nonnegative distance, either one number or one per
// point. Omit plus for symmetric errors. Omit both to hide an axis.
typedef struct tc_plot_errorbar_data2d {
    tc_plot_xy2d samples;
    tc_plot_values x_minus;
    tc_plot_values x_plus;
    tc_plot_values y_minus;
    tc_plot_values y_plus;
} tc_plot_errorbar_data2d;

typedef struct tc_plot_errorbar_style2d {
    tc_plot_color2d color;
    tc_plot_color2d marker_color;
    tc_plot_color2d line_color;
    float width_px;
    float marker_px;
    float cap_px;
    float line_width_px;
} tc_plot_errorbar_style2d;

typedef struct tc_plot_cross_sections_data2d {
    tc_plot_grid_view grid;
    tc_plot_profile_selection selection;
} tc_plot_cross_sections_data2d;

typedef struct tc_plot_cross_sections_style2d {
    float width_px;
} tc_plot_cross_sections_style2d;

typedef struct tc_plot_profile_style2d {
    tc_plot_color2d color;
    uint32_t visible;
} tc_plot_profile_style2d;

typedef struct tc_plot_contour_data2d {
    tc_plot_grid_view grid;
    tc_plot_values levels;
    size_t level_count; // When levels is empty, request this many automatic levels.
} tc_plot_contour_data2d;

typedef struct tc_plot_contour_style2d {
    tc_plot_color2d color;
    float width_px;
    uint32_t colormap; // tc_plot_colormap2d, SOLID uses color
    uint32_t labels;
    uint32_t precision; // Significant digits, 1..17.
} tc_plot_contour_style2d;

// Pixel query result. For Polar x is the original angle, y the original radius.
// For cross sections part is the profile index, coordinate its position.
// For contours part is the level index and coordinate the height.
// For histograms index identifies a bin, and x_min/x_max delimit it.
typedef struct tc_plot_scientific_hit2d {
    size_t index;
    size_t part;
    double x, y;
    double x_min, x_max, y_min, y_max;
    double coordinate;
    float distance_px;
    uint64_t count; // Original histogram bin count, zero for other series.
} tc_plot_scientific_hit2d;

// Passing NULL for style on creation uses the defaults. The chart owns all
// series. Use the normal series functions for name, visibility and removal.
#define TCPLOT_DECLARE_SCIENTIFIC_SERIES(KIND)                                                           \
    TCPLOT_API tc_plot_##KIND##_style2d tc_plot_##KIND##_default_style2d(void);                          \
    TCPLOT_API tc_chart_series_handle2d tc_retained_chart2d_add_##KIND(                                  \
        tc_retained_chart2d* chart, const char* name, bool legend,                                        \
        const tc_plot_##KIND##_data2d* data, const tc_plot_##KIND##_style2d* style);                     \
    TCPLOT_API bool tc_retained_chart2d_##KIND##_set_data(                                                \
        tc_retained_chart2d* chart, tc_chart_series_handle2d series, const tc_plot_##KIND##_data2d* data); \
    TCPLOT_API bool tc_retained_chart2d_##KIND##_set_style(                                               \
        tc_retained_chart2d* chart, tc_chart_series_handle2d series, const tc_plot_##KIND##_style2d* style); \
    TCPLOT_API bool tc_retained_chart2d_##KIND##_get_style(                                               \
        const tc_retained_chart2d* chart, tc_chart_series_handle2d series, tc_plot_##KIND##_style2d* style)

TCPLOT_DECLARE_SCIENTIFIC_SERIES(polar);
TCPLOT_DECLARE_SCIENTIFIC_SERIES(histogram);
TCPLOT_DECLARE_SCIENTIFIC_SERIES(stem);
TCPLOT_DECLARE_SCIENTIFIC_SERIES(errorbar);
TCPLOT_DECLARE_SCIENTIFIC_SERIES(cross_sections);
TCPLOT_DECLARE_SCIENTIFIC_SERIES(contour);
#undef TCPLOT_DECLARE_SCIENTIFIC_SERIES

// The first polar series selects circular axes. Cartesian and polar series
// cannot share an axes rectangle. Removing the last polar series restores XY.
TCPLOT_API bool tc_retained_chart2d_set_polar_axes(tc_retained_chart2d* chart, const tc_plot_polar_axes2d* axes);
TCPLOT_API bool tc_retained_chart2d_get_polar_axes(const tc_retained_chart2d* chart, tc_plot_polar_axes2d* axes);
TCPLOT_API bool tc_retained_chart2d_scientific_nearest(const tc_retained_chart2d* chart,
    tc_chart_series_handle2d series, float x, float y, float max_distance_px, tc_plot_scientific_hit2d* out_hit);

// Copy functions return the required element count on NULL/0, zero on error.
TCPLOT_API size_t tc_retained_chart2d_histogram_bins(const tc_retained_chart2d* chart,
    tc_chart_series_handle2d series, tc_plot_histogram_bin2d* out, size_t capacity);
TCPLOT_API size_t tc_retained_chart2d_contour_levels(const tc_retained_chart2d* chart,
    tc_chart_series_handle2d series, double* out, size_t capacity);
TCPLOT_API size_t tc_retained_chart2d_profile_count(const tc_retained_chart2d* chart, tc_chart_series_handle2d series);
TCPLOT_API size_t tc_retained_chart2d_profile_copy(const tc_retained_chart2d* chart, tc_chart_series_handle2d series,
    size_t index, double* coordinate, double* x, double* y, size_t capacity);
// The required capacity includes the terminating NUL.
TCPLOT_API size_t tc_retained_chart2d_profile_name_copy(const tc_retained_chart2d* chart,
    tc_chart_series_handle2d series, size_t index, char* out_utf8, size_t capacity);
TCPLOT_API bool tc_retained_chart2d_profile_get_style(const tc_retained_chart2d* chart,
    tc_chart_series_handle2d series, size_t index, tc_plot_profile_style2d* style);
// NULL name or style preserves the current value.
TCPLOT_API bool tc_retained_chart2d_profile_set_style(tc_retained_chart2d* chart, tc_chart_series_handle2d series,
    size_t index, const char* name_utf8, const tc_plot_profile_style2d* style);

#ifdef __cplusplus
}
#endif

#pragma once

#include "tcplot/retained_chart3d.h"
#include "tcplot/tc_plot_heatmap_item2d.h"

#ifdef __cplusplus
extern "C" {
#endif

void tcplot_test_interpolation(tc_plot_heatmap_style2d* style, int value);
void tcplot_test_colormap(tc_plot_heatmap_style2d* style, int value);
void tcplot_test_projection(tc_orbit_camera3d_state* state, int value);
int tcplot_test_axis_offset(tc_retained_chart3d* chart, int axis, double offset);

#ifdef __cplusplus
}
#endif

#include "c_enum_inputs.h"

// Exercise the C API from C, where conversion to an enum follows the rules
// for its compatible integer type even for numbers outside the named values.
void tcplot_test_interpolation(tc_plot_heatmap_style2d* style, int value) {
    style->interpolation = (tc_plot_heatmap_interpolation2d)value;
}

void tcplot_test_colormap(tc_plot_heatmap_style2d* style, int value) {
    style->colormap = (tc_plot_colormap2d)value;
}

void tcplot_test_projection(tc_orbit_camera3d_state* state, int value) {
    state->projection_type = (tc_camera_projection3d)value;
}

int tcplot_test_axis_offset(tc_retained_chart3d* chart, int axis, double offset) {
    return tc_retained_chart3d_set_axis_display_offset(chart, (tc_plot_axis3d)axis, offset);
}

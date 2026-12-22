#pragma once

#include <stddef.h>
#include <stdint.h>

// Coordinates refer to nodes. All pointers in input views are borrowed for
// the duration of the call only. z[row * columns + column] is at (x[col], y[row]).
typedef struct tc_plot_grid_view {
    const double* x;
    size_t columns;
    const double* y;
    size_t rows;
    const double* z;
    size_t count;
} tc_plot_grid_view;

// axis 0 selects profiles along X (fixed Y), 1 along Y (fixed X).
// Use either indices or coordinates, with step=1. With both lists empty
// take every step-th profile, starting at index zero.
typedef struct tc_plot_profile_selection {
    uint32_t axis;
    uint32_t step;
    const uint32_t* indices;
    size_t index_count;
    const double* coordinates;
    size_t coordinate_count;
} tc_plot_profile_selection;

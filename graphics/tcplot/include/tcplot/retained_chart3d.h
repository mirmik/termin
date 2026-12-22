#ifndef TCPLOT_RETAINED_CHART3D_H
#define TCPLOT_RETAINED_CHART3D_H

#include <stddef.h>
#include <stdint.h>

#include <termin_visual_scene/tc_builtin_items2d.h>

#include "tcplot/scientific_data.h"
#include "tcplot/tcplot_api.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tc_retained_chart3d tc_retained_chart3d;

// Semantic scalar axes. Cartesian charts accept X/Y/Z; spherical charts accept
// RADIUS. Angular coordinates keep their degree labels.
typedef enum tc_plot_axis3d {
    TC_PLOT_AXIS3D_X = 0,
    TC_PLOT_AXIS3D_Y = 1,
    TC_PLOT_AXIS3D_Z = 2,
    TC_PLOT_AXIS3D_RADIUS = 3
} tc_plot_axis3d;

typedef struct tc_plot_item3d_handle {
    uint64_t scene_id;
    uint32_t index;
    uint32_t generation;
} tc_plot_item3d_handle;

typedef enum tc_plot_item3d_kind {
    TC_PLOT_ITEM3D_INVALID = 0,
    TC_PLOT_ITEM3D_SURFACE = 1,
    TC_PLOT_ITEM3D_SCATTER = 2,
    TC_PLOT_ITEM3D_GRID = 3,
    TC_PLOT_ITEM3D_LINE = 4,
    TC_PLOT_ITEM3D_WATERFALL = 5
} tc_plot_item3d_kind;

typedef enum tc_plot_colormap3d {
    TC_PLOT_COLORMAP3D_JET = 0,
    TC_PLOT_COLORMAP3D_VIRIDIS = 1,
    TC_PLOT_COLORMAP3D_PLASMA = 2,
    TC_PLOT_COLORMAP3D_GRAYSCALE = 3,
    TC_PLOT_COLORMAP3D_COOL_WARM = 4,
    TC_PLOT_COLORMAP3D_SOLID = 5
} tc_plot_colormap3d;

// A mesh uses the original rows and columns. MESH_HIDDEN suppresses edges
// behind the sampled surface. WIREFRAME includes triangle diagonals.
typedef enum tc_surface_mode3d {
    TC_PLOT_SURFACE3D_FILLED = 0,
    TC_PLOT_SURFACE3D_WIREFRAME = 1,
    TC_PLOT_SURFACE3D_MESH = 2,
    TC_PLOT_SURFACE3D_MESH_HIDDEN = 3
} tc_surface_mode3d;

typedef struct tc_surface_item3d_style {
    float color_r;
    float color_g;
    float color_b;
    float color_a;
    uint32_t colormap;
    uint32_t colormap_reversed;
    uint32_t wireframe; // tc_surface_mode3d. The original 0/1 modes retain their ABI.
    uint32_t surface_grid_visible;
    uint32_t surface_grid_row_step;
    uint32_t surface_grid_col_step;
    float surface_grid_width_px;
    float surface_grid_r;
    float surface_grid_g;
    float surface_grid_b;
    float surface_grid_a;
} tc_surface_item3d_style;

typedef struct tc_waterfall_item3d_style {
    tc_visual_color4f color;
    tc_visual_color4f fill_color;
    double baseline;
    uint32_t filled;
    uint32_t cycle_colors;
} tc_waterfall_item3d_style;

typedef struct tc_scatter_item3d_style {
    float color_r;
    float color_g;
    float color_b;
    float color_a;
    float size;
} tc_scatter_item3d_style;

typedef struct tc_line_item3d_style {
    float color_r;
    float color_g;
    float color_b;
    float color_a;
    float thickness;
} tc_line_item3d_style;

typedef struct tc_grid_item3d_style {
    float grid_r;
    float grid_g;
    float grid_b;
    float grid_a;
    /* Angular/radial scale colors for spherical coordinates.
       Cartesian grids use grid RGBA throughout. */
    float x_axis_r;
    float x_axis_g;
    float x_axis_b;
    float y_axis_r;
    float y_axis_g;
    float y_axis_b;
    float z_axis_r;
    float z_axis_g;
    float z_axis_b;
    uint32_t labels_visible;
} tc_grid_item3d_style;

// Screen-space color legend for one retained surface. The legend uses the
// surface's live colormap/reversal and the same scalar range as the shader:
// chart Z bounds for Cartesian surfaces, item radius range for spherical ones.
typedef struct tc_colorbar3d_style {
    uint32_t tick_count;
    float width_px;
    float height_ratio;
    float margin_right_px;
    float text_gap_px;
    float text_size_px;
    float label_r;
    float label_g;
    float label_b;
    float label_a;
    float border_r;
    float border_g;
    float border_b;
    float border_a;
} tc_colorbar3d_style;

typedef struct tc_plot_item3d_snapshot {
    uint32_t kind;
    uint64_t geometry_revision;
    uint64_t style_revision;
    uint64_t gpu_revision;
} tc_plot_item3d_snapshot;

typedef enum tc_camera_projection3d {
    TC_CAMERA_PROJECTION3D_PERSPECTIVE = 0,
    TC_CAMERA_PROJECTION3D_ORTHOGRAPHIC = 1
} tc_camera_projection3d;

// Camera-local axes follow Termin: +X right, +Y forward, +Z up.
typedef struct tc_orbit_camera3d_state {
    double target_x;
    double target_y;
    double target_z;
    double distance;
    double azimuth;
    double elevation;
    double fov_y;
    double near_clip;
    double far_clip;
    tc_camera_projection3d projection_type;
    double ortho_size; // Half the visible height in world units.
} tc_orbit_camera3d_state;

// Orientation of a spherical chart's angular coordinate system. The polar axis
// is the direction of polar angle 0. zero_longitude_direction is the direction
// at polar angle pi/2 and longitude 0. Inputs are normalized and orthogonalized;
// zero directions parallel to the polar axis are rejected.
typedef struct tc_spherical_coordinate_frame3d {
    double polar_axis_x;
    double polar_axis_y;
    double polar_axis_z;
    double zero_longitude_x;
    double zero_longitude_y;
    double zero_longitude_z;
} tc_spherical_coordinate_frame3d;

TCPLOT_API tc_retained_chart3d* tc_retained_chart3d_create(void* gpu_host);
// Immutable spherical mode: all grid items use reference circles and radial
// scales. The default frame uses longitude around +Z and polar angle from +Z.
TCPLOT_API tc_retained_chart3d* tc_retained_chart3d_create_spherical(void* gpu_host);
TCPLOT_API tc_retained_chart3d* tc_retained_chart3d_create_spherical_with_frame(
    void* gpu_host, const tc_spherical_coordinate_frame3d* frame);
TCPLOT_API void tc_retained_chart3d_destroy(tc_retained_chart3d* chart);
// A chart may be created before a graphics domain exists by passing null.
// Attach the domain before the first render. Reattaching to the same host is
// idempotent; changing hosts releases device-owned state first.
TCPLOT_API int tc_retained_chart3d_attach_gpu_host(tc_retained_chart3d* chart, void* gpu_host);

TCPLOT_API uint64_t tc_retained_chart3d_scene_id(const tc_retained_chart3d* chart);
TCPLOT_API size_t tc_retained_chart3d_item_count(const tc_retained_chart3d* chart);
TCPLOT_API int tc_retained_chart3d_item_is_valid(const tc_retained_chart3d* chart, tc_plot_item3d_handle item);
TCPLOT_API int tc_retained_chart3d_item_snapshot(const tc_retained_chart3d* chart,
                                                 tc_plot_item3d_handle item,
                                                 tc_plot_item3d_snapshot* snapshot);
TCPLOT_API int tc_retained_chart3d_destroy_item(tc_retained_chart3d* chart, tc_plot_item3d_handle item);
// Destroy all data-bearing items while preserving the chart grid, camera,
// labels and presentation settings.
TCPLOT_API void tc_retained_chart3d_clear_data(tc_retained_chart3d* chart);

TCPLOT_API tc_plot_item3d_handle tc_retained_chart3d_add_surface(tc_retained_chart3d* chart,
                                                                 const double* x,
                                                                 const double* y,
                                                                 const double* z,
                                                                 uint32_t rows,
                                                                 uint32_t columns,
                                                                 const tc_surface_item3d_style* style);
TCPLOT_API int tc_retained_chart3d_surface_set_data(tc_retained_chart3d* chart,
                                                    tc_plot_item3d_handle surface,
                                                    const double* x,
                                                    const double* y,
                                                    const double* z,
                                                    uint32_t rows,
                                                    uint32_t columns);
TCPLOT_API tc_surface_item3d_style tc_plot_mesh_default_style3d(void);
// The grid contains 1D axes and row-major Z. A null style selects a mesh
// with hidden edges and unit strides. An explicit style must use a mesh mode.
// The returned item is an ordinary Cartesian surface and can change modes.
TCPLOT_API tc_plot_item3d_handle tc_retained_chart3d_add_mesh(
    tc_retained_chart3d* chart, const tc_plot_grid_view* grid, const tc_surface_item3d_style* style);
TCPLOT_API int tc_retained_chart3d_surface_set_grid_data(
    tc_retained_chart3d* chart, tc_plot_item3d_handle surface, const tc_plot_grid_view* grid);
// radii[row * columns + column], columns index azimuth, rows index polar angle.
// Both angle axes must be strictly increasing; polar angles lie in [0, pi].
// Closed azimuth requires >=3 columns and span <2*pi (omit repeated endpoint).
// Open azimuth allows span <=2*pi. Radii must be finite and nonnegative;
// all radii in a pole row must agree. Only valid for a spherical chart.
TCPLOT_API tc_plot_item3d_handle tc_retained_chart3d_add_spherical_surface(
    tc_retained_chart3d* chart, const double* azimuths, uint32_t columns,
    const double* polar_angles, uint32_t rows, const double* radii,
    int close_azimuth, const tc_surface_item3d_style* style);
// Preserves angular topology and camera. count must equal input rows*columns.
TCPLOT_API int tc_retained_chart3d_spherical_surface_set_radii(
    tc_retained_chart3d* chart, tc_plot_item3d_handle surface, const double* radii, size_t count);
TCPLOT_API int tc_retained_chart3d_surface_set_style(tc_retained_chart3d* chart,
                                                     tc_plot_item3d_handle surface,
                                                     const tc_surface_item3d_style* style);
TCPLOT_API int tc_retained_chart3d_surface_get_style(const tc_retained_chart3d* chart,
                                                     tc_plot_item3d_handle surface,
                                                     tc_surface_item3d_style* style);

TCPLOT_API tc_plot_item3d_handle tc_retained_chart3d_add_scatter(tc_retained_chart3d* chart,
                                                                 const double* x,
                                                                 const double* y,
                                                                 const double* z,
                                                                 size_t count,
                                                                 const tc_scatter_item3d_style* style);
TCPLOT_API int tc_retained_chart3d_scatter_set_data(tc_retained_chart3d* chart,
                                                    tc_plot_item3d_handle scatter,
                                                    const double* x,
                                                    const double* y,
                                                    const double* z,
                                                    size_t count);
TCPLOT_API int tc_retained_chart3d_scatter_set_style(tc_retained_chart3d* chart,
                                                     tc_plot_item3d_handle scatter,
                                                     const tc_scatter_item3d_style* style);
TCPLOT_API int tc_retained_chart3d_scatter_get_style(const tc_retained_chart3d* chart,
                                                     tc_plot_item3d_handle scatter,
                                                     tc_scatter_item3d_style* style);

TCPLOT_API tc_plot_item3d_handle tc_retained_chart3d_add_line(tc_retained_chart3d* chart,
                                                              const double* x,
                                                              const double* y,
                                                              const double* z,
                                                              size_t count,
                                                              const tc_line_item3d_style* style);
TCPLOT_API int tc_retained_chart3d_line_set_data(tc_retained_chart3d* chart,
                                                 tc_plot_item3d_handle line,
                                                 const double* x,
                                                 const double* y,
                                                 const double* z,
                                                 size_t count);
TCPLOT_API int tc_retained_chart3d_line_set_style(tc_retained_chart3d* chart,
                                                  tc_plot_item3d_handle line,
                                                  const tc_line_item3d_style* style);
TCPLOT_API int tc_retained_chart3d_line_get_style(const tc_retained_chart3d* chart,
                                                  tc_plot_item3d_handle line,
                                                  tc_line_item3d_style* style);

TCPLOT_API tc_waterfall_item3d_style tc_plot_waterfall_default_style3d(void);
// All grid and selection data is copied. A null selection on creation takes
// all rows. On data replacement it preserves the previous selection.
TCPLOT_API tc_plot_item3d_handle tc_retained_chart3d_add_waterfall(
    tc_retained_chart3d* chart, const tc_plot_grid_view* grid, const tc_plot_profile_selection* selection,
    const tc_waterfall_item3d_style* style);
TCPLOT_API int tc_retained_chart3d_waterfall_set_data(
    tc_retained_chart3d* chart, tc_plot_item3d_handle item, const tc_plot_grid_view* grid,
    const tc_plot_profile_selection* selection);
TCPLOT_API int tc_retained_chart3d_waterfall_set_selection(
    tc_retained_chart3d* chart, tc_plot_item3d_handle item, const tc_plot_profile_selection* selection);
TCPLOT_API int tc_retained_chart3d_waterfall_set_style(
    tc_retained_chart3d* chart, tc_plot_item3d_handle item, const tc_waterfall_item3d_style* style);
TCPLOT_API int tc_retained_chart3d_waterfall_get_style(
    const tc_retained_chart3d* chart, tc_plot_item3d_handle item, tc_waterfall_item3d_style* style);
// Overrides the line color of each profile in selection order. A zero count
// clears overrides. Changing the number of profiles also clears overrides.
TCPLOT_API int tc_retained_chart3d_waterfall_set_colors(
    tc_retained_chart3d* chart, tc_plot_item3d_handle item, const tc_visual_color4f* colors, size_t count);

TCPLOT_API tc_plot_item3d_handle tc_retained_chart3d_add_grid(tc_retained_chart3d* chart,
                                                              const tc_grid_item3d_style* style);
TCPLOT_API int tc_retained_chart3d_grid_set_style(tc_retained_chart3d* chart,
                                                  tc_plot_item3d_handle grid,
                                                  const tc_grid_item3d_style* style);
TCPLOT_API int tc_retained_chart3d_grid_get_style(const tc_retained_chart3d* chart,
                                                  tc_plot_item3d_handle grid,
                                                  tc_grid_item3d_style* style);
TCPLOT_API tc_plot_item3d_handle tc_retained_chart3d_grid_part(const tc_retained_chart3d* chart);
TCPLOT_API int tc_retained_chart3d_set_grid_part(tc_retained_chart3d* chart, tc_plot_item3d_handle grid);

// Enable or reconfigure the optional screen-space colorbar. `surface` must be
// a live surface from this chart. Passing an empty label omits the title.
TCPLOT_API int tc_retained_chart3d_set_colorbar(tc_retained_chart3d* chart,
                                                tc_plot_item3d_handle surface,
                                                const char* label,
                                                const tc_colorbar3d_style* style);
TCPLOT_API void tc_retained_chart3d_clear_colorbar(tc_retained_chart3d* chart);

// Display-only settings persist across grid/surface/colorbar replacement.
// Labels show raw_value + offset; geometry, tick positions and color mapping
// remain in raw coordinates. Colorbars share their Z or RADIUS axis settings.
// Unsupported axes and non-finite numbers fail without changing chart state.
TCPLOT_API int tc_retained_chart3d_set_axis_display_offset(
    tc_retained_chart3d* chart, tc_plot_axis3d axis, double offset);
TCPLOT_API int tc_retained_chart3d_get_axis_display_offset(
    const tc_retained_chart3d* chart, tc_plot_axis3d axis, double* offset);
// Overrides are keyed by raw value. Visible overrides add a label even when
// automatic ticks omit that value. Null removes an override; empty hides text.
TCPLOT_API int tc_retained_chart3d_set_axis_tick_label(
    tc_retained_chart3d* chart, tc_plot_axis3d axis, double value, const char* label);
TCPLOT_API int tc_retained_chart3d_clear_axis_tick_labels(
    tc_retained_chart3d* chart, tc_plot_axis3d axis);

// Chart background in sRGB RGBA, default (0.08, 0.09, 0.11, 1).
// All channels must be finite and in [0, 1]. Alpha is linear coverage.
// Applies on the next render without changing data, camera or presentation.
TCPLOT_API int tc_retained_chart3d_set_background_color(
    tc_retained_chart3d* chart, tc_visual_color4f color);
TCPLOT_API int tc_retained_chart3d_get_background_color(
    const tc_retained_chart3d* chart, tc_visual_color4f* color);

TCPLOT_API void tc_retained_chart3d_set_axis_labels(tc_retained_chart3d* chart,
                                                    const char* x_label,
                                                    const char* y_label,
                                                    const char* z_label);
TCPLOT_API int tc_retained_chart3d_set_surface_shading(tc_retained_chart3d* chart, int enabled, float strength);
TCPLOT_API int tc_retained_chart3d_set_light_direction(tc_retained_chart3d* chart, float x, float y, float z);
TCPLOT_API int tc_retained_chart3d_set_axis_scale(tc_retained_chart3d* chart, float x, float y, float z);
TCPLOT_API int tc_retained_chart3d_set_msaa_samples(tc_retained_chart3d* chart, int samples);
TCPLOT_API int tc_retained_chart3d_msaa_samples(const tc_retained_chart3d* chart);

TCPLOT_API int tc_retained_chart3d_get_camera(const tc_retained_chart3d* chart, tc_orbit_camera3d_state* state);
TCPLOT_API int tc_retained_chart3d_set_camera(tc_retained_chart3d* chart, const tc_orbit_camera3d_state* state);
TCPLOT_API void tc_retained_chart3d_fit_camera(tc_retained_chart3d* chart);
TCPLOT_API void tc_retained_chart3d_reset_camera(tc_retained_chart3d* chart);
// Select orthographic projection and canonical isometric angles, then fit data.
TCPLOT_API void tc_retained_chart3d_set_isometric_camera(tc_retained_chart3d* chart);

TCPLOT_API int tc_retained_chart3d_pointer_down(tc_retained_chart3d* chart, float x, float y, int button);
TCPLOT_API void tc_retained_chart3d_pointer_move(tc_retained_chart3d* chart, float x, float y);
TCPLOT_API void tc_retained_chart3d_pointer_up(tc_retained_chart3d* chart, float x, float y, int button);
TCPLOT_API int tc_retained_chart3d_wheel(tc_retained_chart3d* chart, float x, float y, float delta);

TCPLOT_API uint32_t tc_retained_chart3d_render(tc_retained_chart3d* chart, int width, int height);
TCPLOT_API void tc_retained_chart3d_release_gpu(tc_retained_chart3d* chart);
TCPLOT_API void tc_retained_chart3d_detach_gpu_host(tc_retained_chart3d* chart);

#ifdef __cplusplus
}
#endif

#endif

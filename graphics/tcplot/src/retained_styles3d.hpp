#pragma once

#include <cmath>
#include <initializer_list>
#include <limits>
#include <stdexcept>

#include "tcplot/retained_chart3d.h"

// Defaults, validation and change detection for the public 3D style records.
// These rules are independent of scene lifetime, snapshots and GPU state.
namespace tcplot::detail::styles3d {

    inline bool finite_color(float r, float g, float b, float a) {
        return std::isfinite(r) && std::isfinite(g) && std::isfinite(b) && std::isfinite(a);
    }

    inline tc_surface_item3d_style default_surface_style() {
        return {
            1.0f,
            1.0f,
            1.0f,
            1.0f,
            TC_PLOT_COLORMAP3D_VIRIDIS,
            0,
            0,
            0,
            8,
            8,
            1.25f,
            0.04f,
            0.04f,
            0.04f,
            1.0f,
        };
    }

    inline tc_surface_item3d_style default_mesh_style() {
        auto style = default_surface_style();
        style.wireframe = TC_PLOT_SURFACE3D_MESH_HIDDEN;
        style.surface_grid_row_step = style.surface_grid_col_step = 1;
        return style;
    }

    inline tc_waterfall_item3d_style default_waterfall_style() {
        return {{0.20f, 0.87f, 0.94f, 1.0f}, {0.09f, 0.19f, 0.28f, 1.0f}, 0, 0, 1};
    }

    inline tc_scatter_item3d_style default_scatter_style() {
        return {1.0f, 0.35f, 0.15f, 1.0f, 4.0f};
    }

    inline tc_line_item3d_style default_line_style() {
        return {0.12f, 0.47f, 0.71f, 1.0f, 1.5f};
    }

    inline tc_grid_item3d_style default_grid_style() {
        return {
            0.42f,
            0.45f,
            0.52f,
            1.0f,
            0.95f,
            0.24f,
            0.22f,
            0.25f,
            0.86f,
            0.38f,
            0.28f,
            0.48f,
            1.0f,
            1,
        };
    }

    inline tc_colorbar3d_style default_colorbar_style() {
        return {
            5,
            18.0f,
            0.62f,
            18.0f,
            8.0f,
            13.0f,
            0.80f,
            0.80f,
            0.80f,
            1.0f,
            0.42f,
            0.45f,
            0.52f,
            1.0f,
        };
    }

    inline void validate(const tc_surface_item3d_style& style) {
        if (!finite_color(style.color_r, style.color_g, style.color_b, style.color_a) ||
            !std::isfinite(style.surface_grid_width_px) || style.surface_grid_width_px <= 0 ||
            !finite_color(style.surface_grid_r, style.surface_grid_g, style.surface_grid_b, style.surface_grid_a) ||
            style.surface_grid_row_step == 0 || style.surface_grid_col_step == 0 ||
            style.wireframe > TC_PLOT_SURFACE3D_MESH_HIDDEN) {
            throw std::invalid_argument("invalid retained surface style");
        }
        if (style.colormap > TC_PLOT_COLORMAP3D_SOLID)
            throw std::invalid_argument("invalid surface colormap");
    }

    inline void validate_profile_color(tc_visual_color4f color) {
        for (const float channel : {color.r, color.g, color.b, color.a}) {
            if (!std::isfinite(channel) || channel < 0 || channel > 1)
                throw std::invalid_argument("waterfall color channels must be finite and in [0, 1]");
        }
    }

    inline void validate(const tc_waterfall_item3d_style& style) {
        validate_profile_color(style.color);
        validate_profile_color(style.fill_color);
        if (!std::isfinite(style.baseline) || std::abs(style.baseline) > std::numeric_limits<float>::max() ||
            style.filled > 1 || style.cycle_colors > 1)
            throw std::invalid_argument("invalid waterfall baseline or display flags");
    }

    inline bool same_color(tc_visual_color4f left, tc_visual_color4f right) {
        return left.r == right.r && left.g == right.g && left.b == right.b && left.a == right.a;
    }

    inline bool same_style(const tc_waterfall_item3d_style& left, const tc_waterfall_item3d_style& right) {
        return same_color(left.color, right.color) && same_color(left.fill_color, right.fill_color) &&
               left.baseline == right.baseline && left.filled == right.filled && left.cycle_colors == right.cycle_colors;
    }

    inline void validate(const tc_scatter_item3d_style& style) {
        if (!finite_color(style.color_r, style.color_g, style.color_b, style.color_a) || !std::isfinite(style.size) ||
            style.size <= 0) {
            throw std::invalid_argument("invalid retained scatter style");
        }
    }

    inline void validate(const tc_line_item3d_style& style) {
        if (!finite_color(style.color_r, style.color_g, style.color_b, style.color_a) ||
            !std::isfinite(style.thickness) || style.thickness <= 0) {
            throw std::invalid_argument("invalid retained line style");
        }
    }

    inline void validate(const tc_grid_item3d_style& style) {
        if (!finite_color(style.grid_r, style.grid_g, style.grid_b, style.grid_a) ||
            !finite_color(style.x_axis_r, style.x_axis_g, style.x_axis_b, 1.0f) ||
            !finite_color(style.y_axis_r, style.y_axis_g, style.y_axis_b, 1.0f) ||
            !finite_color(style.z_axis_r, style.z_axis_g, style.z_axis_b, 1.0f)) {
            throw std::invalid_argument("invalid retained grid style");
        }
    }

    inline void validate(const tc_colorbar3d_style& style) {
        if (style.tick_count < 2 || style.tick_count > 32 || !std::isfinite(style.width_px) ||
            style.width_px <= 0 || !std::isfinite(style.height_ratio) || style.height_ratio <= 0 ||
            style.height_ratio > 1 || !std::isfinite(style.margin_right_px) || style.margin_right_px < 0 ||
            !std::isfinite(style.text_gap_px) || style.text_gap_px < 0 || !std::isfinite(style.text_size_px) ||
            style.text_size_px <= 0 || !finite_color(style.label_r, style.label_g, style.label_b, style.label_a) ||
            !finite_color(style.border_r, style.border_g, style.border_b, style.border_a)) {
            throw std::invalid_argument("invalid retained colorbar style");
        }
    }

    inline bool same_style(const tc_surface_item3d_style& left, const tc_surface_item3d_style& right) {
        return left.color_r == right.color_r && left.color_g == right.color_g && left.color_b == right.color_b &&
               left.color_a == right.color_a && left.colormap == right.colormap &&
               left.colormap_reversed == right.colormap_reversed && left.wireframe == right.wireframe &&
               left.surface_grid_visible == right.surface_grid_visible &&
               left.surface_grid_row_step == right.surface_grid_row_step &&
               left.surface_grid_col_step == right.surface_grid_col_step &&
               left.surface_grid_width_px == right.surface_grid_width_px &&
               left.surface_grid_r == right.surface_grid_r && left.surface_grid_g == right.surface_grid_g &&
               left.surface_grid_b == right.surface_grid_b && left.surface_grid_a == right.surface_grid_a;
    }

    inline bool same_style(const tc_scatter_item3d_style& left, const tc_scatter_item3d_style& right) {
        return left.color_r == right.color_r && left.color_g == right.color_g && left.color_b == right.color_b &&
               left.color_a == right.color_a && left.size == right.size;
    }

    inline bool same_style(const tc_line_item3d_style& left, const tc_line_item3d_style& right) {
        return left.color_r == right.color_r && left.color_g == right.color_g && left.color_b == right.color_b &&
               left.color_a == right.color_a && left.thickness == right.thickness;
    }

    inline bool same_style(const tc_grid_item3d_style& left, const tc_grid_item3d_style& right) {
        return left.grid_r == right.grid_r && left.grid_g == right.grid_g && left.grid_b == right.grid_b &&
               left.grid_a == right.grid_a && left.x_axis_r == right.x_axis_r && left.x_axis_g == right.x_axis_g &&
               left.x_axis_b == right.x_axis_b && left.y_axis_r == right.y_axis_r && left.y_axis_g == right.y_axis_g &&
               left.y_axis_b == right.y_axis_b && left.z_axis_r == right.z_axis_r && left.z_axis_g == right.z_axis_g &&
               left.z_axis_b == right.z_axis_b && left.labels_visible == right.labels_visible;
    }

} // namespace tcplot::detail::styles3d

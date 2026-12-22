#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include "tcplot/plot_scene3d_render_item_source.hpp"
#include "tcplot/scientific_views.hpp"

namespace tcplot::detail {

    // Both stream sizes are in vertices. Each draw uses a 32-bit byte count.
    inline constexpr std::size_t kPlot3DFloatsPerVertex = 19;
    inline constexpr std::size_t kMaxVertices = UINT32_MAX / sizeof(float) / kPlot3DFloatsPerVertex;

    inline bool is_mesh(std::uint32_t mode) {
        return mode == TC_PLOT_SURFACE3D_MESH || mode == TC_PLOT_SURFACE3D_MESH_HIDDEN;
    }

    inline std::size_t mesh_edges(std::size_t rows, std::size_t columns, const tc_surface_item3d_style& style) {
        const auto row_count = (rows - 2) / style.surface_grid_row_step + 2;
        const auto column_count = (columns - 2) / style.surface_grid_col_step + 2;
        return row_count * (columns - 1) + column_count * (rows - 1);
    }

    inline void check_surface_dimensions(std::size_t rows, std::size_t columns,
                                         const tc_surface_item3d_style& style) {
        if (rows < 2 || columns < 2 || rows > UINT32_MAX || columns > UINT32_MAX ||
            rows > std::numeric_limits<std::ptrdiff_t>::max() / sizeof(double) / columns)
            throw std::invalid_argument("invalid Cartesian surface dimensions");
        const auto vertices_per_cell = style.wireframe == TC_PLOT_SURFACE3D_WIREFRAME ? 12 : 6;
        if ((style.wireframe != TC_PLOT_SURFACE3D_MESH &&
             (rows - 1) * (columns - 1) > kMaxVertices / vertices_per_cell) ||
            (is_mesh(style.wireframe) && mesh_edges(rows, columns, style) > kMaxVertices / 2))
            throw std::invalid_argument("surface draw stream exceeds the transient upload ABI");
    }

    struct SurfaceVertices {
        std::vector<double> x, y, z;
        std::uint32_t rows, columns;
    };

    inline SurfaceVertices expand_surface_grid(GridView grid, const tc_surface_item3d_style& style) {
        check_surface_dimensions(grid.y.size(), grid.x.size(), style);
        validate_grid(grid);
        for (const auto values : {grid.x, grid.y, grid.z}) {
            if (std::any_of(values.begin(), values.end(), [](double value) {
                    return !std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max();
                }))
                throw std::invalid_argument("Cartesian surface coordinates must be finite and fit the GPU range");
        }
        SurfaceVertices data{
            std::vector<double>(grid.z.size()), std::vector<double>(grid.z.size()),
            {grid.z.begin(), grid.z.end()}, static_cast<uint32_t>(grid.y.size()), static_cast<uint32_t>(grid.x.size())};
        for (std::size_t row = 0; row < grid.y.size(); ++row) {
            const auto offset = row * grid.x.size();
            std::copy(grid.x.begin(), grid.x.end(), data.x.begin() + offset);
            std::fill_n(data.y.begin() + offset, grid.x.size(), grid.y[row]);
        }
        return data;
    }

    inline bool waterfall_fits(std::size_t samples, std::size_t profiles, bool filled) {
        return samples >= 2 && profiles <= kMaxVertices / (filled ? 6 : 2) / (samples - 1);
    }

    // Keep the original table for changes to the selection. Only the sampled
    // profiles are published to the renderer. Build replacements off to the
    // side so an invalid selection can never damage a live chart.
    struct WaterfallData {
        std::vector<double> x, y, z;
        std::size_t step = 1;
        std::vector<std::uint32_t> indices;
        std::vector<double> coordinates;
        std::shared_ptr<const PlotWaterfallGeometry3D> geometry;
        std::vector<tc_visual_color4f> colors;
        tc_waterfall_item3d_style style{};
        bool has_samples = false;
        std::array<double, 3> bounds_min{}, bounds_max{};

        ProfileSelection selection() const {
            return {geometry->axis, step, indices, coordinates};
        }

        void select(GridView grid, ProfileSelection selection) {
            const auto samples = selection.axis == ProfileAxis::AlongX ? grid.x : grid.y;
            // Selection by coordinate can expand a small table into arbitrarily
            // many interpolated profiles. Reject impossible uploads before
            // creating the first sampled row.
            if (!waterfall_fits(samples.size(), profile_count(grid, selection), style.filled))
                throw std::invalid_argument("waterfall profiles need at least two samples and must fit the upload ABI");
            auto next = std::make_shared<PlotWaterfallGeometry3D>();
            next->axis = selection.axis;
            next->profiles = extract_profiles(grid, selection);
            next->samples.assign(samples.begin(), samples.end());
            std::vector<std::uint32_t> next_indices(selection.indices.begin(), selection.indices.end());
            std::vector<double> next_coordinates(selection.coordinates.begin(), selection.coordinates.end());
            const bool along_x = selection.axis == ProfileAxis::AlongX;
            bool found = false;
            std::array<double, 3> lower{}, upper{};
            for (const auto& profile : next->profiles) {
                for (std::size_t i = 0; i < samples.size(); ++i) {
                    if (std::isnan(profile.values[i]))
                        continue;
                    const std::array<double, 3> point{
                        along_x ? samples[i] : profile.coordinate,
                        along_x ? profile.coordinate : samples[i],
                        profile.values[i]};
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        if (!std::isfinite(point[axis]) || std::abs(point[axis]) > std::numeric_limits<float>::max())
                            throw std::invalid_argument("waterfall sample exceeds GPU coordinate range");
                        lower[axis] = found ? std::min(lower[axis], point[axis]) : point[axis];
                        upper[axis] = found ? std::max(upper[axis], point[axis]) : point[axis];
                    }
                    found = true;
                }
            }
            has_samples = found;
            bounds_min = lower;
            bounds_max = upper;
            if (next->profiles.size() != colors.size())
                colors.clear();
            geometry = std::move(next);
            step = selection.step;
            indices = std::move(next_indices);
            coordinates = std::move(next_coordinates);
        }

        void set_data(GridView grid, ProfileSelection selection) {
            WaterfallData next;
            next.style = style;
            next.select(grid, selection);
            next.x.assign(grid.x.begin(), grid.x.end());
            next.y.assign(grid.y.begin(), grid.y.end());
            next.z.assign(grid.z.begin(), grid.z.end());
            if (next.geometry->profiles.size() == colors.size())
                next.colors = std::move(colors);
            *this = std::move(next);
        }
    };

} // namespace tcplot::detail

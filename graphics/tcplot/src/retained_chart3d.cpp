#include "tcplot/retained_chart3d.h"
#include "tcplot/plot_scene3d_render_item_source.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <tcbase/tc_log.hpp>
#include <tgfx2/descriptors.hpp>
#include <tgfx2/enums.hpp>
#include <tgfx2/i_render_device.hpp>

#include "c_enum.hpp"
#include "plot_scene3d_render_item_encoder.hpp"
#include "orbit_camera_state.hpp"
#include "cartesian_grid3d.hpp"
#include "plot_scene3d_render_pipeline.hpp"
#include "retained_styles3d.hpp"
#include "scientific_series3d.hpp"
#include "tcplot/gpu_host.hpp"
#include "tcplot/orbit_camera.hpp"

namespace {

    namespace styles3d = tcplot::detail::styles3d;

    class RetainedChart3D;

    class PlotScene3DRenderItemSource final : public termin::RenderItemSource {
    public:
        explicit PlotScene3DRenderItemSource(RetainedChart3D& scene)
            : scene_(&scene) {}

    protected:
        const char* source_name() const noexcept override;
        bool collect_items(const termin::RenderItemSourceRequest& request,
                           termin::RenderItemCollection& output,
                           termin::RenderItemSnapshotCounters& counters) override;

    private:
        RetainedChart3D* scene_;
    };

    std::atomic<std::uint64_t> g_next_plot_scene3d_id{1};

    tc_plot_item3d_handle invalid_item() {
        return {0, std::numeric_limits<std::uint32_t>::max(), 0};
    }

    std::vector<double> copy_values(const double* values, std::size_t count) {
        if (!values || count == 0) {
            throw std::invalid_argument("retained 3D item data must not be empty");
        }
        std::vector<double> result(values, values + count);
        if (!std::all_of(result.begin(), result.end(), [](double value) {
                return std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max();
            })) {
            throw std::invalid_argument("retained 3D item data must be finite and fit the GPU range");
        }
        return result;
    }

    tcplot::detail::SurfaceVertices copy_surface(const double* x, const double* y, const double* z,
                                                 std::uint32_t rows, std::uint32_t columns,
                                                 const tc_surface_item3d_style& style) {
        tcplot::detail::check_surface_dimensions(rows, columns, style);
        const auto count = static_cast<std::size_t>(rows) * columns;
        return {copy_values(x, count), copy_values(y, count), copy_values(z, count), rows, columns};
    }

    struct SphericalCoordinateFrame {
        std::array<double, 3> polar{0.0, 0.0, 1.0};
        std::array<double, 3> zero_longitude{1.0, 0.0, 0.0};
        std::array<double, 3> quarter_longitude{0.0, 1.0, 0.0};
    };

    SphericalCoordinateFrame spherical_coordinate_frame(
        const tc_spherical_coordinate_frame3d* value) {
        if (!value)
            return {};

        const auto normalize = [](std::array<double, 3> vector, const char* name) {
            if (!std::all_of(vector.begin(), vector.end(), [](double component) {
                    return std::isfinite(component);
                }))
                throw std::invalid_argument(std::string(name) + " must be finite");
            const double length = std::hypot(vector[0], vector[1], vector[2]);
            if (length <= 1e-12)
                throw std::invalid_argument(std::string(name) + " must be non-zero");
            for (double& component : vector)
                component /= length;
            return vector;
        };

        SphericalCoordinateFrame result;
        result.polar = normalize(
            {value->polar_axis_x, value->polar_axis_y, value->polar_axis_z},
            "spherical polar axis");
        std::array<double, 3> zero{
            value->zero_longitude_x,
            value->zero_longitude_y,
            value->zero_longitude_z,
        };
        if (!std::all_of(zero.begin(), zero.end(), [](double component) {
                return std::isfinite(component);
            }))
            throw std::invalid_argument("spherical zero-longitude direction must be finite");
        const double projection = zero[0] * result.polar[0] + zero[1] * result.polar[1] +
                                  zero[2] * result.polar[2];
        for (size_t axis = 0; axis < 3; ++axis)
            zero[axis] -= projection * result.polar[axis];
        result.zero_longitude = normalize(zero, "spherical zero-longitude direction");
        result.quarter_longitude = {
            result.polar[1] * result.zero_longitude[2] - result.polar[2] * result.zero_longitude[1],
            result.polar[2] * result.zero_longitude[0] - result.polar[0] * result.zero_longitude[2],
            result.polar[0] * result.zero_longitude[1] - result.polar[1] * result.zero_longitude[0],
        };
        return result;
    }

    class RetainedChart3D {
    public:
        explicit RetainedChart3D(
            bool spherical = false,
            const tc_spherical_coordinate_frame3d* spherical_frame = nullptr)
            : scene_id_(g_next_plot_scene3d_id.fetch_add(1)),
              spherical_(spherical),
              spherical_frame_(spherical_coordinate_frame(spherical_frame)) {
            if (spherical_) {
                x_label_ = "azimuth";
                y_label_ = "polar";
                z_label_ = "r";
            }
            grid_part_ = add_grid(styles3d::default_grid_style());
        }

        explicit RetainedChart3D(tcplot::GpuHost& host)
            : RetainedChart3D() {
            attach(host);
        }

        ~RetainedChart3D() {
            detach_gpu_host();
        }

        std::uint64_t scene_id() const {
            return scene_id_;
        }

        void attach(tcplot::GpuHost& host) {
            if (host_ == &host)
                return;
            detach_gpu_host();
            host_ = &host;
            render_pipeline_ = std::make_unique<tcplot::PlotScene3DRenderPipeline>(host, msaa_samples_);
        }

        std::size_t item_count() const {
            return static_cast<std::size_t>(
                std::count_if(slots_.begin(), slots_.end(), [](const Slot& slot) { return slot.alive; }));
        }

        bool valid(tc_plot_item3d_handle handle) const {
            return resolve(handle) != nullptr;
        }

        bool snapshot(tc_plot_item3d_handle handle, tc_plot_item3d_snapshot& result) const {
            const Slot* slot = resolve(handle);
            if (!slot)
                return false;
            result.kind = static_cast<std::uint32_t>(slot->kind);
            result.geometry_revision = slot->geometry_revision;
            result.style_revision = slot->style_revision;
            result.gpu_revision = slot->gpu_revision;
            return true;
        }

        template <class Prepare>
        tc_plot_item3d_handle add_surface(const tc_surface_item3d_style& style, Prepare prepare) {
            if (spherical_)
                throw std::invalid_argument("Cartesian surfaces require a Cartesian chart");
            styles3d::validate(style);
            auto vertices = prepare(style);
            Slot& slot = allocate(TC_PLOT_ITEM3D_SURFACE);
            assign_surface(slot, std::move(vertices));
            slot.surface_style = style;
            invalidate_render(slot);
            invalidate_grid_geometry();
            fit_camera();
            return handle(slot);
        }

        tc_plot_item3d_handle add_spherical_surface(const double* azimuths, uint32_t columns,
                                                   const double* polar_angles, uint32_t rows,
                                                   const double* radii, bool close_azimuth,
                                                   const tc_surface_item3d_style& style) {
            if (!spherical_)
                throw std::invalid_argument("spherical surfaces require a spherical chart");
            if (tcplot::detail::is_mesh(style.wireframe))
                throw std::invalid_argument("row and column meshes require a Cartesian surface");
            if (rows < 2 || columns < (close_azimuth ? 3u : 2u) ||
                columns == std::numeric_limits<uint32_t>::max())
                throw std::invalid_argument("invalid spherical surface dimensions");
            styles3d::validate(style);
            Slot prepared;
            prepared.azimuths = copy_values(azimuths, columns);
            prepared.polar_angles = copy_values(polar_angles, rows);
            const auto increasing = [](const std::vector<double>& values) {
                return std::adjacent_find(values.begin(), values.end(),
                    [](double a, double b) { return a >= b; }) == values.end();
            };
            constexpr double pi = 3.14159265358979323846;
            const double span = prepared.azimuths.back() - prepared.azimuths.front();
            if (!increasing(prepared.azimuths) || !increasing(prepared.polar_angles) ||
                prepared.polar_angles.front() < 0.0 || prepared.polar_angles.back() > pi ||
                span > 2.0 * pi || (close_azimuth && span >= 2.0 * pi))
                throw std::invalid_argument("invalid spherical angular axes");
            prepared.spherical_surface = true;
            prepared.close_azimuth = close_azimuth;
            prepared.rows = rows;
            prepared.columns = columns + (close_azimuth ? 1 : 0);
            prepared.surface_style = style;
            set_spherical_geometry(prepared, radii, static_cast<size_t>(rows) * columns);
            Slot& slot = allocate(TC_PLOT_ITEM3D_SURFACE);
            prepared.index = slot.index;
            prepared.generation = slot.generation;
            prepared.alive = true;
            prepared.kind = TC_PLOT_ITEM3D_SURFACE;
            slot = std::move(prepared);
            invalidate_render(slot);
            invalidate_grid_geometry();
            fit_camera();
            return handle(slot);
        }

        bool set_spherical_radii(tc_plot_item3d_handle handle, const double* radii, size_t count) {
            Slot* slot = resolve(handle, TC_PLOT_ITEM3D_SURFACE);
            if (!slot)
                return false;
            if (!slot->spherical_surface)
                throw std::invalid_argument("radius updates require a spherical surface");
            set_spherical_geometry(*slot, radii, count);
            ++slot->geometry_revision;
            invalidate_render(*slot);
            invalidate_grid_geometry();
            return true;
        }

        tc_plot_item3d_handle add_scatter(const double* x,
                                          const double* y,
                                          const double* z,
                                          std::size_t count,
                                          const tc_scatter_item3d_style& style) {
            styles3d::validate(style);
            std::vector<double> copied_x = copy_values(x, count);
            std::vector<double> copied_y = copy_values(y, count);
            std::vector<double> copied_z = copy_values(z, count);
            Slot& slot = allocate(TC_PLOT_ITEM3D_SCATTER);
            slot.x = std::move(copied_x);
            slot.y = std::move(copied_y);
            slot.z = std::move(copied_z);
            slot.scatter_style = style;
            invalidate_render(slot);
            invalidate_grid_geometry();
            fit_camera();
            return handle(slot);
        }

        tc_plot_item3d_handle add_line(
            const double* x, const double* y, const double* z, std::size_t count, const tc_line_item3d_style& style) {
            if (count < 2) {
                throw std::invalid_argument("retained line requires at least two points");
            }
            styles3d::validate(style);
            std::vector<double> copied_x = copy_values(x, count);
            std::vector<double> copied_y = copy_values(y, count);
            std::vector<double> copied_z = copy_values(z, count);
            Slot& slot = allocate(TC_PLOT_ITEM3D_LINE);
            slot.x = std::move(copied_x);
            slot.y = std::move(copied_y);
            slot.z = std::move(copied_z);
            slot.line_style = style;
            invalidate_render(slot);
            invalidate_grid_geometry();
            fit_camera();
            return handle(slot);
        }

        template <class Prepare>
        bool set_surface_data(tc_plot_item3d_handle handle, Prepare prepare) {
            Slot* slot = resolve(handle, TC_PLOT_ITEM3D_SURFACE);
            if (!slot)
                return false;
            if (slot->spherical_surface)
                throw std::invalid_argument("spherical surface geometry must be updated with radii");
            assign_surface(*slot, prepare(slot->surface_style));
            ++slot->geometry_revision;
            ++slot->render_revision;
            slot->gpu_revision = 0;
            invalidate_grid_geometry();
            return true;
        }

        tc_plot_item3d_handle add_waterfall(tcplot::GridView grid, tcplot::ProfileSelection selection,
                                             const tc_waterfall_item3d_style& style) {
            if (spherical_)
                throw std::invalid_argument("waterfalls require a Cartesian chart");
            styles3d::validate(style);
            auto prepared = std::make_unique<tcplot::detail::WaterfallData>();
            prepared->style = style;
            prepared->set_data(grid, selection);
            Slot& slot = allocate(TC_PLOT_ITEM3D_WATERFALL);
            slot.waterfall = std::move(prepared);
            invalidate_render(slot);
            invalidate_grid_geometry();
            fit_camera();
            return handle(slot);
        }

        void set_waterfall_data(tc_plot_item3d_handle handle, tcplot::GridView grid,
                                const tc_plot_profile_selection* selection) {
            Slot& slot = require_waterfall(handle);
            auto& waterfall = *slot.waterfall;
            waterfall.set_data(grid, selection ? tcplot::profile_selection(*selection) : waterfall.selection());
            ++slot.geometry_revision;
            invalidate_render(slot);
            invalidate_grid_geometry();
        }

        void set_waterfall_selection(tc_plot_item3d_handle handle, tcplot::ProfileSelection selection) {
            Slot& slot = require_waterfall(handle);
            auto& waterfall = *slot.waterfall;
            waterfall.select({waterfall.x, waterfall.y, waterfall.z}, selection);
            ++slot.geometry_revision;
            invalidate_render(slot);
            invalidate_grid_geometry();
        }

        void set_waterfall_style(tc_plot_item3d_handle handle, const tc_waterfall_item3d_style& style) {
            Slot& slot = require_waterfall(handle);
            styles3d::validate(style);
            const auto& previous = slot.waterfall->style;
            if (styles3d::same_style(style, previous))
                return;
            const auto& geometry = *slot.waterfall->geometry;
            if (!tcplot::detail::waterfall_fits(geometry.samples.size(), geometry.profiles.size(), style.filled))
                throw std::invalid_argument("waterfall draw stream exceeds the transient upload ABI");
            if (style.filled != previous.filled || (style.filled && style.baseline != previous.baseline))
                invalidate_grid_geometry();
            slot.waterfall->style = style;
            ++slot.style_revision;
            invalidate_render(slot);
        }

        tc_waterfall_item3d_style waterfall_style(tc_plot_item3d_handle handle) const {
            const Slot* slot = resolve(handle, TC_PLOT_ITEM3D_WATERFALL);
            if (!slot)
                throw std::invalid_argument("invalid waterfall handle");
            return slot->waterfall->style;
        }

        void set_waterfall_colors(tc_plot_item3d_handle handle, std::span<const tc_visual_color4f> colors) {
            Slot& slot = require_waterfall(handle);
            if (!colors.empty() && colors.size() != slot.waterfall->geometry->profiles.size())
                throw std::invalid_argument("waterfall requires one color per selected profile");
            for (const auto& color : colors)
                styles3d::validate_profile_color(color);
            auto& previous = slot.waterfall->colors;
            if (std::equal(previous.begin(), previous.end(), colors.begin(), colors.end(), styles3d::same_color))
                return;
            previous.assign(colors.begin(), colors.end());
            ++slot.style_revision;
            invalidate_render(slot);
        }

        bool set_scatter_data(
            tc_plot_item3d_handle handle, const double* x, const double* y, const double* z, std::size_t count) {
            Slot* slot = resolve(handle, TC_PLOT_ITEM3D_SCATTER);
            if (!slot)
                return false;
            std::vector<double> copied_x = copy_values(x, count);
            std::vector<double> copied_y = copy_values(y, count);
            std::vector<double> copied_z = copy_values(z, count);
            slot->x = std::move(copied_x);
            slot->y = std::move(copied_y);
            slot->z = std::move(copied_z);
            ++slot->geometry_revision;
            ++slot->render_revision;
            slot->gpu_revision = 0;
            invalidate_grid_geometry();
            return true;
        }

        bool set_line_data(
            tc_plot_item3d_handle handle, const double* x, const double* y, const double* z, std::size_t count) {
            Slot* slot = resolve(handle, TC_PLOT_ITEM3D_LINE);
            if (!slot)
                return false;
            if (count < 2) {
                throw std::invalid_argument("retained line requires at least two points");
            }
            std::vector<double> copied_x = copy_values(x, count);
            std::vector<double> copied_y = copy_values(y, count);
            std::vector<double> copied_z = copy_values(z, count);
            slot->x = std::move(copied_x);
            slot->y = std::move(copied_y);
            slot->z = std::move(copied_z);
            ++slot->geometry_revision;
            ++slot->render_revision;
            slot->gpu_revision = 0;
            invalidate_grid_geometry();
            return true;
        }

        tc_plot_item3d_handle add_grid(const tc_grid_item3d_style& style) {
            styles3d::validate(style);
            Slot& slot = allocate(TC_PLOT_ITEM3D_GRID);
            slot.grid_style = style;
            invalidate_render(slot);
            return handle(slot);
        }

        bool set_surface_style(tc_plot_item3d_handle handle, const tc_surface_item3d_style& style) {
            Slot* slot = resolve(handle, TC_PLOT_ITEM3D_SURFACE);
            if (!slot)
                return false;
            styles3d::validate(style);
            if (slot->spherical_surface && tcplot::detail::is_mesh(style.wireframe))
                throw std::invalid_argument("row and column meshes require a Cartesian surface");
            if (!slot->spherical_surface)
                tcplot::detail::check_surface_dimensions(slot->rows, slot->columns, style);
            if (styles3d::same_style(slot->surface_style, style))
                return true;
            slot->surface_style = style;
            ++slot->style_revision;
            ++slot->render_revision;
            slot->gpu_revision = 0;
            return true;
        }

        bool set_scatter_style(tc_plot_item3d_handle handle, const tc_scatter_item3d_style& style) {
            Slot* slot = resolve(handle, TC_PLOT_ITEM3D_SCATTER);
            if (!slot)
                return false;
            styles3d::validate(style);
            if (styles3d::same_style(slot->scatter_style, style))
                return true;
            slot->scatter_style = style;
            ++slot->style_revision;
            ++slot->render_revision;
            slot->gpu_revision = 0;
            return true;
        }

        bool set_line_style(tc_plot_item3d_handle handle, const tc_line_item3d_style& style) {
            Slot* slot = resolve(handle, TC_PLOT_ITEM3D_LINE);
            if (!slot)
                return false;
            styles3d::validate(style);
            if (styles3d::same_style(slot->line_style, style))
                return true;
            slot->line_style = style;
            ++slot->style_revision;
            ++slot->render_revision;
            slot->gpu_revision = 0;
            return true;
        }

        bool set_grid_style(tc_plot_item3d_handle handle, const tc_grid_item3d_style& style) {
            Slot* slot = resolve(handle, TC_PLOT_ITEM3D_GRID);
            if (!slot)
                return false;
            styles3d::validate(style);
            if (styles3d::same_style(slot->grid_style, style))
                return true;
            slot->grid_style = style;
            ++slot->style_revision;
            ++slot->render_revision;
            slot->gpu_revision = 0;
            return true;
        }

        bool surface_style(tc_plot_item3d_handle handle, tc_surface_item3d_style& style) const {
            const Slot* slot = resolve(handle, TC_PLOT_ITEM3D_SURFACE);
            if (!slot)
                return false;
            style = slot->surface_style;
            return true;
        }

        bool scatter_style(tc_plot_item3d_handle handle, tc_scatter_item3d_style& style) const {
            const Slot* slot = resolve(handle, TC_PLOT_ITEM3D_SCATTER);
            if (!slot)
                return false;
            style = slot->scatter_style;
            return true;
        }

        bool line_style(tc_plot_item3d_handle handle, tc_line_item3d_style& style) const {
            const Slot* slot = resolve(handle, TC_PLOT_ITEM3D_LINE);
            if (!slot)
                return false;
            style = slot->line_style;
            return true;
        }

        bool grid_style(tc_plot_item3d_handle handle, tc_grid_item3d_style& style) const {
            const Slot* slot = resolve(handle, TC_PLOT_ITEM3D_GRID);
            if (!slot)
                return false;
            style = slot->grid_style;
            return true;
        }

        bool destroy(tc_plot_item3d_handle item) {
            Slot* slot = resolve(item);
            if (!slot)
                return false;
            const bool affected_bounds = slot->kind != TC_PLOT_ITEM3D_GRID;
            free_.push_back(item.index);
            if (same(grid_part_, item))
                grid_part_ = invalid_item();
            // Release large grids even if the slot is subsequently reused for
            // a tiny series. Existing snapshots own their own immutable data.
            Slot empty;
            empty.index = item.index;
            empty.generation = item.generation + 1;
            if (empty.generation == 0)
                ++empty.generation;
            *slot = std::move(empty);
            if (affected_bounds) {
                invalidate_grid_geometry();
                fit_camera();
            }
            return true;
        }

        void clear_data() {
            std::vector<tc_plot_item3d_handle> data_items;
            data_items.reserve(slots_.size());
            for (std::uint32_t index = 0; index < slots_.size(); ++index) {
                const Slot& slot = slots_[index];
                if (slot.alive && slot.kind != TC_PLOT_ITEM3D_GRID) {
                    data_items.push_back({scene_id_, index, slot.generation});
                }
            }
            for (const tc_plot_item3d_handle item : data_items) {
                destroy(item);
            }
        }

        tc_plot_item3d_handle grid_part() const {
            return grid_part_;
        }

        bool set_grid_part(tc_plot_item3d_handle grid) {
            if (grid.scene_id == 0) {
                grid_part_ = invalid_item();
                return true;
            }
            if (!resolve(grid, TC_PLOT_ITEM3D_GRID))
                return false;
            grid_part_ = grid;
            return true;
        }

        bool set_colorbar(tc_plot_item3d_handle surface, std::string label, const tc_colorbar3d_style& style) {
            if (!resolve(surface, TC_PLOT_ITEM3D_SURFACE))
                return false;
            styles3d::validate(style);
            colorbar_surface_ = surface;
            colorbar_label_ = std::move(label);
            colorbar_style_ = style;
            return true;
        }

        void clear_colorbar() {
            colorbar_surface_ = invalid_item();
            colorbar_label_.clear();
        }

        void set_axis_labels(std::string x, std::string y, std::string z) {
            x_label_ = std::move(x);
            y_label_ = std::move(y);
            z_label_ = std::move(z);
        }

        size_t display_axis_index(const tc_plot_axis3d& axis) const {
            const auto index = tcplot::detail::c_enum_value(axis);
            if ((spherical_ && index == TC_PLOT_AXIS3D_RADIUS) ||
                (!spherical_ && index >= TC_PLOT_AXIS3D_X && index <= TC_PLOT_AXIS3D_Z))
                return static_cast<size_t>(index);
            throw std::invalid_argument("display axis is unavailable in this coordinate system");
        }

        void set_axis_display_offset(const tc_plot_axis3d& axis, double offset) {
            const auto index = display_axis_index(axis);
            if (!std::isfinite(offset))
                throw std::invalid_argument("axis display offset must be finite");
            axis_display_[index].offset = offset;
        }

        double axis_display_offset(const tc_plot_axis3d& axis) const {
            return axis_display_[display_axis_index(axis)].offset;
        }

        void set_axis_tick_label(const tc_plot_axis3d& axis, double value, const char* label) {
            const auto index = display_axis_index(axis);
            if (!std::isfinite(value))
                throw std::invalid_argument("axis tick value must be finite");
            if (label)
                axis_display_[index].tick_labels[value] = label;
            else
                axis_display_[index].tick_labels.erase(value);
        }

        void clear_axis_tick_labels(const tc_plot_axis3d& axis) {
            axis_display_[display_axis_index(axis)].tick_labels.clear();
        }

        void set_background_color(tc_visual_color4f color) {
            for (float channel : {color.r, color.g, color.b, color.a}) {
                if (!std::isfinite(channel) || channel < 0.0f || channel > 1.0f)
                    throw std::invalid_argument("background color channels must be finite and in [0, 1]");
            }
            background_color_ = color;
        }

        tc_visual_color4f background_color() const {
            return background_color_;
        }

        void set_shading(bool enabled, float strength) {
            if (!std::isfinite(strength)) {
                throw std::invalid_argument("shading strength must be finite");
            }
            shading_ = enabled;
            shading_strength_ = std::clamp(strength, 0.0f, 1.0f);
        }

        void set_light(float x, float y, float z) {
            const float length = std::sqrt(x * x + y * y + z * z);
            if (!std::isfinite(length) || length <= 1e-6f) {
                throw std::invalid_argument("light direction must be non-zero");
            }
            light_ = {x / length, y / length, z / length};
        }

        void set_axis_scale(float x, float y, float z) {
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || x <= 0 || y <= 0 || z <= 0) {
                throw std::invalid_argument("axis scales must be finite and positive");
            }
            axis_scale_[0] = x;
            axis_scale_[1] = y;
            axis_scale_[2] = z;
        }

        void set_msaa_samples(int samples) {
            if (samples < 1 || samples > 16 || (samples & (samples - 1)) != 0) {
                throw std::invalid_argument("MSAA samples must be a power of two between 1 and 16");
            }
            if (samples == msaa_samples_)
                return;
            msaa_samples_ = samples;
            release_targets();
            render_pipeline_.reset();
            if (host_) {
                render_pipeline_ = std::make_unique<tcplot::PlotScene3DRenderPipeline>(*host_, msaa_samples_);
            }
        }

        int msaa_samples() const {
            return msaa_samples_;
        }

        tc_orbit_camera3d_state camera_state() const {
            return tcplot::detail::camera_state(camera_);
        }

        void set_camera(const tc_orbit_camera3d_state& state) {
            const auto projection = tcplot::detail::c_enum_value(state.projection_type);
            if (!std::isfinite(state.target_x) || !std::isfinite(state.target_y) || !std::isfinite(state.target_z) ||
                !std::isfinite(state.distance) || state.distance <= 0 || !std::isfinite(state.azimuth) ||
                !std::isfinite(state.elevation) || !std::isfinite(state.fov_y) || state.fov_y <= 0 ||
                state.fov_y >= 3.14159265358979323846 ||
                !std::isfinite(state.near_clip) || state.near_clip <= 0 || !std::isfinite(state.far_clip) ||
                state.far_clip <= state.near_clip || !std::isfinite(state.ortho_size) || state.ortho_size <= 0 ||
                (projection != TC_CAMERA_PROJECTION3D_PERSPECTIVE && projection != TC_CAMERA_PROJECTION3D_ORTHOGRAPHIC)) {
                throw std::invalid_argument("invalid orbit camera state");
            }
            tcplot::detail::apply_camera_state(camera_, state);
            pan_gesture_.reset();
            dragging_ = false;
        }

        void fit_camera() {
            double lo[3], hi[3];
            bounds(lo, hi);
            const termin::Vec3 scaled_lo{lo[0] * axis_scale_[0], lo[1] * axis_scale_[1], lo[2] * axis_scale_[2]};
            const termin::Vec3 scaled_hi{hi[0] * axis_scale_[0], hi[1] * axis_scale_[1], hi[2] * axis_scale_[2]};
            camera_.fit_bounds(termin::AABB{{std::min(scaled_lo.x, scaled_hi.x),
                                              std::min(scaled_lo.y, scaled_hi.y),
                                              std::min(scaled_lo.z, scaled_hi.z)},
                                             {std::max(scaled_lo.x, scaled_hi.x),
                                              std::max(scaled_lo.y, scaled_hi.y),
                                              std::max(scaled_lo.z, scaled_hi.z)}},
                               width_ > 0 && height_ > 0 ? static_cast<double>(width_) / height_ : 1.0);
        }

        void set_isometric_camera() {
            camera_.set_isometric();
            dragging_ = false;
            pan_gesture_.reset();
            fit_camera();
        }

        void reset_camera() {
            // fit_bounds deliberately preserves the viewing direction so that
            // adding or removing data does not surprise an interacting user.
            // An explicit reset has different semantics: restore the canonical
            // OrbitCamera orientation and projection, then frame current data.
            camera_ = tcplot::OrbitCamera{};
            dragging_ = false;
            fit_camera();
        }

        bool pointer_down(float x, float y, int button) {
            if (button != 0 && button != 2)
                return false;
            pan_gesture_.reset();
            if (button == 2) {
                pan_gesture_ = camera_.begin_pan(
                    termin::Vec2{x, y},
                    termin::Rect2{0.0, 0.0, static_cast<double>(width_), static_cast<double>(height_)});
                if (!pan_gesture_) {
                    tc_log_error("[tcplot] cannot begin retained 3D camera pan without a valid rendered viewport");
                    return false;
                }
            }
            dragging_ = true;
            drag_button_ = button;
            drag_x_ = x;
            drag_y_ = y;
            return true;
        }

        void pointer_move(float x, float y) {
            if (!dragging_)
                return;
            const float dx = x - drag_x_;
            const float dy = y - drag_y_;
            drag_x_ = x;
            drag_y_ = y;
            if (drag_button_ == 0) {
                camera_.orbit(-dx * 0.005f, dy * 0.005f);
            } else {
                if (!pan_gesture_ || !camera_.pan(*pan_gesture_, termin::Vec2{x, y})) {
                    tc_log_error("[tcplot] failed to update retained 3D camera pan gesture");
                }
            }
        }

        void pointer_up() {
            dragging_ = false;
            pan_gesture_.reset();
        }

        bool wheel(float delta) {
            if (delta == 0 || !std::isfinite(delta))
                return false;
            camera_.zoom(delta > 0 ? 0.9f : 1.0f / 0.9f);
            return true;
        }

        std::uint32_t render(int width, int height) {
            if (width <= 0 || height <= 0) {
                throw std::invalid_argument("invalid retained Chart3D target size");
            }
            if (!host_ || !render_pipeline_) {
                throw std::runtime_error("retained Chart3D has no attached GpuHost");
            }
            ensure_offscreen(width, height);
            PlotScene3DRenderItemSource item_source(*this);
            termin::RenderItemSnapshot item_snapshot;
            if (!item_source.publish(item_snapshot, {.debug_name = "RetainedChart3D render"})) {
                throw std::runtime_error("failed to publish retained Chart3D render items");
            }

            const tcplot::PlotScene3DRenderResult render_result = render_pipeline_->execute(item_snapshot,
                                                                                            scene_id_,
                                                                                            grid_part_.index,
                                                                                            grid_part_.generation,
                                                                                            colorbar_surface_.index,
                                                                                            colorbar_surface_.generation,
                                                                                            colorbar_label_,
                                                                                            colorbar_style_,
                                                                                            background_color_,
                                                                                            color_,
                                                                                            width,
                                                                                            height);
            if (!render_result.success)
                return 0;
            for (const tcplot::PlotScene3DRenderedItem& rendered_item : render_result.rendered_items) {
                if (rendered_item.object_id >= slots_.size()) {
                    continue;
                }
                Slot& slot = slots_[static_cast<std::size_t>(rendered_item.object_id)];
                if (slot.alive && slot.generation == rendered_item.generation) {
                    slot.gpu_revision = slot.render_revision;
                }
            }
            return color_.id;
        }

        void release_gpu() {
            for (Slot& slot : slots_) {
                slot.gpu_revision = 0;
            }
            if (render_pipeline_)
                render_pipeline_->release_gpu();
            release_targets();
        }

        void detach_gpu_host() {
            release_gpu();
            render_pipeline_.reset();
            host_ = nullptr;
        }

    private:
        friend class PlotScene3DRenderItemSource;

        struct Slot {
            std::uint32_t index = 0;
            std::uint32_t generation = 1;
            bool alive = false;
            tc_plot_item3d_kind kind = TC_PLOT_ITEM3D_INVALID;
            std::uint64_t geometry_revision = 1;
            std::uint64_t style_revision = 1;
            std::uint64_t render_revision = 1;
            std::uint64_t gpu_revision = 0;
            std::vector<double> x;
            std::vector<double> y;
            std::vector<double> z;
            std::uint32_t rows = 0;
            std::uint32_t columns = 0;
            bool spherical_surface = false;
            bool close_azimuth = false;
            std::vector<double> azimuths;
            std::vector<double> polar_angles;
            double radius_min = 0.0;
            double radius_max = 1.0;
            tc_surface_item3d_style surface_style{};
            tc_scatter_item3d_style scatter_style{};
            tc_line_item3d_style line_style{};
            tc_grid_item3d_style grid_style{};
            std::unique_ptr<tcplot::detail::WaterfallData> waterfall;
            mutable std::shared_ptr<const tcplot::PlotScene3DItemRenderData> published_render_data;
            mutable std::uint64_t published_geometry_revision = 0;
            mutable std::uint64_t published_style_revision = 0;
        };

        static void assign_surface(Slot& slot, tcplot::detail::SurfaceVertices vertices) {
            slot.x = std::move(vertices.x);
            slot.y = std::move(vertices.y);
            slot.z = std::move(vertices.z);
            slot.rows = vertices.rows;
            slot.columns = vertices.columns;
        }

        Slot& require_waterfall(tc_plot_item3d_handle handle) {
            Slot* slot = resolve(handle, TC_PLOT_ITEM3D_WATERFALL);
            if (!slot)
                throw std::invalid_argument("invalid waterfall handle");
            return *slot;
        }

        Slot& allocate(tc_plot_item3d_kind kind) {
            std::uint32_t index;
            if (free_.empty()) {
                index = static_cast<std::uint32_t>(slots_.size());
                slots_.push_back({});
                slots_.back().index = index;
            } else {
                index = free_.back();
                free_.pop_back();
            }
            Slot& slot = slots_[index];
            slot.alive = true;
            slot.kind = kind;
            return slot;
        }

        void set_spherical_geometry(Slot& slot, const double* values, size_t count) const {
            const size_t input_columns = slot.azimuths.size();
            if (count != slot.polar_angles.size() * input_columns)
                throw std::invalid_argument("radius count must equal angular rows times columns");
            const auto radii = copy_values(values, count);
            const auto range = std::minmax_element(radii.begin(), radii.end());
            if (*range.first < 0.0 || *range.second > std::numeric_limits<float>::max())
                throw std::invalid_argument("radii must be nonnegative and representable by the GPU");
            constexpr double pi = 3.14159265358979323846;
            std::vector<double> x(static_cast<size_t>(slot.rows) * slot.columns);
            std::vector<double> y(x.size());
            std::vector<double> z(x.size());
            for (size_t row = 0; row < slot.rows; ++row) {
                const double polar = slot.polar_angles[row];
                const bool pole = polar == 0.0 || polar == pi;
                for (size_t column = 0; column < input_columns; ++column) {
                    double radius = radii[row * input_columns + column];
                    if (pole) {
                        const double pole_radius = radii[row * input_columns];
                        if (std::abs(radius - pole_radius) >
                            1e-12 * std::max(1.0, std::max(radius, pole_radius)))
                            throw std::invalid_argument("radii at a shared pole must agree");
                        radius = pole_radius;
                    }
                    const size_t index = row * slot.columns + column;
                    const double azimuth = slot.azimuths[column];
                    const double local_x = pole ? 0.0 : radius * std::sin(polar) * std::cos(azimuth);
                    const double local_y = pole ? 0.0 : radius * std::sin(polar) * std::sin(azimuth);
                    const double local_z = radius * std::cos(polar);
                    x[index] = spherical_frame_.zero_longitude[0] * local_x +
                               spherical_frame_.quarter_longitude[0] * local_y +
                               spherical_frame_.polar[0] * local_z;
                    y[index] = spherical_frame_.zero_longitude[1] * local_x +
                               spherical_frame_.quarter_longitude[1] * local_y +
                               spherical_frame_.polar[1] * local_z;
                    z[index] = spherical_frame_.zero_longitude[2] * local_x +
                               spherical_frame_.quarter_longitude[2] * local_y +
                               spherical_frame_.polar[2] * local_z;
                }
                if (slot.close_azimuth) {
                    const size_t first = row * slot.columns;
                    x[first + input_columns] = x[first];
                    y[first + input_columns] = y[first];
                    z[first + input_columns] = z[first];
                }
            }
            slot.x = std::move(x);
            slot.y = std::move(y);
            slot.z = std::move(z);
            slot.radius_min = *range.first;
            slot.radius_max = *range.second;
        }

        tc_plot_item3d_handle handle(const Slot& slot) const {
            return {scene_id_, slot.index, slot.generation};
        }

        Slot* resolve(tc_plot_item3d_handle item) {
            if (item.scene_id != scene_id_ || item.index >= slots_.size()) {
                return nullptr;
            }
            Slot& slot = slots_[item.index];
            return slot.alive && slot.generation == item.generation ? &slot : nullptr;
        }

        const Slot* resolve(tc_plot_item3d_handle item) const {
            return const_cast<RetainedChart3D*>(this)->resolve(item);
        }

        Slot* resolve(tc_plot_item3d_handle item, tc_plot_item3d_kind kind) {
            Slot* slot = resolve(item);
            return slot && slot->kind == kind ? slot : nullptr;
        }

        const Slot* resolve(tc_plot_item3d_handle item, tc_plot_item3d_kind kind) const {
            const Slot* slot = resolve(item);
            return slot && slot->kind == kind ? slot : nullptr;
        }

        static bool same(tc_plot_item3d_handle left, tc_plot_item3d_handle right) {
            return left.scene_id == right.scene_id && left.index == right.index && left.generation == right.generation;
        }

        void invalidate_render(Slot& slot) {
            ++slot.render_revision;
            slot.gpu_revision = 0;
        }

        void invalidate_grid_geometry() {
            for (Slot& slot : slots_) {
                if (!slot.alive || slot.kind != TC_PLOT_ITEM3D_GRID) {
                    continue;
                }
                ++slot.geometry_revision;
                ++slot.render_revision;
                slot.gpu_revision = 0;
            }
        }

        void bounds(double lo[3], double hi[3]) const {
            if (spherical_) {
                double radius = 0.0;
                for (const Slot& slot : slots_) {
                    if (!slot.alive || slot.kind == TC_PLOT_ITEM3D_GRID)
                        continue;
                    for (size_t index = 0; index < slot.x.size(); ++index)
                        radius = std::max(radius, std::hypot(slot.x[index], slot.y[index], slot.z[index]));
                }
                if (radius <= 0.0)
                    radius = 1.0;
                for (int axis = 0; axis < 3; ++axis) {
                    lo[axis] = -radius;
                    hi[axis] = radius;
                }
                return;
            }
            for (int axis = 0; axis < 3; ++axis) {
                lo[axis] = std::numeric_limits<double>::infinity();
                hi[axis] = -std::numeric_limits<double>::infinity();
            }
            bool found = false;
            for (const Slot& slot : slots_) {
                if (slot.alive && slot.kind == TC_PLOT_ITEM3D_WATERFALL) {
                    const auto& waterfall = *slot.waterfall;
                    if (waterfall.has_samples) {
                        for (int axis = 0; axis < 3; ++axis) {
                            lo[axis] = std::min(lo[axis], waterfall.bounds_min[axis]);
                            hi[axis] = std::max(hi[axis], waterfall.bounds_max[axis]);
                        }
                        if (waterfall.style.filled) {
                            lo[2] = std::min(lo[2], waterfall.style.baseline);
                            hi[2] = std::max(hi[2], waterfall.style.baseline);
                        }
                        found = true;
                    }
                    continue;
                }
                if (!slot.alive || (slot.kind != TC_PLOT_ITEM3D_SURFACE && slot.kind != TC_PLOT_ITEM3D_SCATTER &&
                                    slot.kind != TC_PLOT_ITEM3D_LINE)) {
                    continue;
                }
                for (std::size_t index = 0; index < slot.x.size(); ++index) {
                    const double values[3] = {slot.x[index], slot.y[index], slot.z[index]};
                    for (int axis = 0; axis < 3; ++axis) {
                        lo[axis] = std::min(lo[axis], values[axis]);
                        hi[axis] = std::max(hi[axis], values[axis]);
                    }
                    found = true;
                }
            }
            if (!found) {
                lo[0] = lo[1] = lo[2] = 0.0;
                hi[0] = hi[1] = hi[2] = 1.0;
            }
            for (int axis = 0; axis < 3; ++axis) {
                if (hi[axis] - lo[axis] <= 1e-12) {
                    lo[axis] -= 0.5;
                    hi[axis] += 0.5;
                }
            }
        }

        tcplot::PlotScene3DFrameRenderState frame_render_state() const {
            tcplot::PlotScene3DFrameRenderState frame;
            frame.camera = camera_state();
            frame.axis_display = axis_display_;
            frame.axis_scale = {
                axis_scale_[0],
                axis_scale_[1],
                axis_scale_[2],
            };
            frame.surface_shading = shading_;
            frame.surface_shading_strength = shading_strength_;
            frame.surface_light_direction = {light_.x, light_.y, light_.z};
            bounds(frame.bounds_min.data(), frame.bounds_max.data());
            frame.spherical_coordinates = spherical_;
            frame.grid_radius = spherical_ ? frame.bounds_max[0] : 0.0;
            frame.spherical_polar_axis = spherical_frame_.polar;
            frame.spherical_zero_longitude = spherical_frame_.zero_longitude;
            frame.spherical_quarter_longitude = spherical_frame_.quarter_longitude;
            frame.x_label = x_label_;
            frame.y_label = y_label_;
            frame.z_label = z_label_;
            return frame;
        }

        Slot* resolve_render_item(const tc_render_item& item) {
            if (item.source.domain_id != tcplot::PLOT_RENDER_ITEM_SOURCE_DOMAIN ||
                item.source.namespace_id != scene_id_ || item.source.object_id >= slots_.size()) {
                return nullptr;
            }
            Slot& slot = slots_[static_cast<size_t>(item.source.object_id)];
            return slot.alive && slot.generation == item.source.generation ? &slot : nullptr;
        }

        void ensure_offscreen(int width, int height) {
            if (width_ == width && height_ == height && color_.id != 0) {
                return;
            }
            if (color_.id != 0)
                host_->device().destroy(color_);

            tgfx::TextureDesc color_desc;
            color_desc.width = static_cast<std::uint32_t>(width);
            color_desc.height = static_cast<std::uint32_t>(height);
            color_desc.format = tgfx::PixelFormat::RGBA8_UNorm;
            color_desc.usage =
                tgfx::TextureUsage::Sampled | tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopySrc |
                tgfx::TextureUsage::CopyDst;
            color_desc.sample_count = 1;
            color_ = host_->device().create_texture(color_desc);
            if (color_.id == 0) {
                throw std::runtime_error("failed to create retained Chart3D output texture");
            }
            width_ = width;
            height_ = height;
        }

        void release_targets() {
            if (host_) {
                if (color_.id != 0)
                    host_->device().destroy(color_);
            }
            color_ = {};
            width_ = 0;
            height_ = 0;
        }

        tcplot::GpuHost* host_ = nullptr;
        std::unique_ptr<tcplot::PlotScene3DRenderPipeline> render_pipeline_;
        std::uint64_t scene_id_;
        const bool spherical_;
        const SphericalCoordinateFrame spherical_frame_;
        std::vector<Slot> slots_;
        std::vector<std::uint32_t> free_;
        tc_plot_item3d_handle grid_part_ = invalid_item();
        tc_plot_item3d_handle colorbar_surface_ = invalid_item();
        std::string colorbar_label_;
        tc_colorbar3d_style colorbar_style_ = styles3d::default_colorbar_style();
        tcplot::OrbitCamera camera_;
        bool shading_ = true;
        float shading_strength_ = 0.38f;
        termin::Vec3f light_{-0.4f, -0.6f, 0.7f};
        float axis_scale_[3] = {1, 1, 1};
        std::array<tcplot::PlotAxis3DDisplay, 4> axis_display_;
        tc_visual_color4f background_color_{0.08f, 0.09f, 0.11f, 1.0f};
        std::string x_label_ = "x";
        std::string y_label_ = "y";
        std::string z_label_ = "z";
        bool dragging_ = false;
        int drag_button_ = 0;
        float drag_x_ = 0;
        float drag_y_ = 0;
        std::optional<termin::OrbitCameraPan> pan_gesture_;
        tgfx::TextureHandle color_{};
        int width_ = 0;
        int height_ = 0;
        int msaa_samples_ = 4;
    };

    const char* PlotScene3DRenderItemSource::source_name() const noexcept {
        return "PlotScene3DRenderItemSource";
    }

    bool PlotScene3DRenderItemSource::collect_items(const termin::RenderItemSourceRequest&,
                                                    termin::RenderItemCollection& output,
                                                    termin::RenderItemSnapshotCounters& counters) {
        if (!scene_) {
            tc::Log::error("[PlotScene3DRenderItemSource] retained chart scene is unavailable");
            return false;
        }
        tcplot::ensure_plot_scene3d_render_item_encoders_registered();

        const tcplot::PlotScene3DFrameRenderState frame = scene_->frame_render_state();

        counters.source_traversals = 1;
        for (const RetainedChart3D::Slot& slot : scene_->slots_) {
            if (!slot.alive) {
                continue;
            }

            uint32_t render_kind = TC_RENDER_ITEM_KIND_INVALID;
            switch (slot.kind) {
            case TC_PLOT_ITEM3D_SURFACE:
                render_kind = tcplot::PLOT_RENDER_ITEM_KIND_SURFACE;
                break;
            case TC_PLOT_ITEM3D_SCATTER:
                render_kind = tcplot::PLOT_RENDER_ITEM_KIND_SCATTER;
                break;
            case TC_PLOT_ITEM3D_GRID:
                render_kind = tcplot::PLOT_RENDER_ITEM_KIND_GRID;
                break;
            case TC_PLOT_ITEM3D_LINE:
                render_kind = tcplot::PLOT_RENDER_ITEM_KIND_LINE;
                break;
            case TC_PLOT_ITEM3D_WATERFALL:
                render_kind = tcplot::PLOT_RENDER_ITEM_KIND_WATERFALL;
                break;
            default:
                tc::Log::error("[PlotScene3DRenderItemSource] unsupported retained item kind %u",
                               static_cast<unsigned>(slot.kind));
                return false;
            }

            tc_render_item item{};
            item.kind = render_kind;
            item.material = tc_material_handle_invalid();
            item.material_phase_index = SIZE_MAX;
            item.source.domain_id = tcplot::PLOT_RENDER_ITEM_SOURCE_DOMAIN;
            item.source.namespace_id = scene_->scene_id_;
            item.source.object_id = slot.index;
            item.source.generation = slot.generation;
            item.source.subobject_id = 0;
            const bool grid_faces_changed = slot.kind == TC_PLOT_ITEM3D_GRID && !frame.spherical_coordinates &&
                slot.published_render_data &&
                slot.published_render_data->grid_back_high != tcplot::detail::cartesian_grid_back_high(frame);
            if (!slot.published_render_data || slot.published_geometry_revision != slot.geometry_revision ||
                slot.published_style_revision != slot.style_revision || grid_faces_changed) {
                auto data = std::make_shared<tcplot::PlotScene3DItemRenderData>();
                data->kind = slot.kind;
                data->x = slot.x;
                data->y = slot.y;
                data->z = slot.z;
                data->rows = slot.rows;
                data->columns = slot.columns;
                data->spherical_surface = slot.spherical_surface;
                data->radius_min = slot.radius_min;
                data->radius_max = slot.radius_max;
                data->surface_style = slot.surface_style;
                data->scatter_style = slot.scatter_style;
                data->line_style = slot.line_style;
                data->grid_style = slot.grid_style;
                if (slot.kind == TC_PLOT_ITEM3D_SURFACE) {
                    tcplot::build_plot_scene3d_surface_draw_stream(*data);
                    if (data->draw_vertex_count == 0 && !data->spherical_surface) {
                        tc::Log::error("[PlotScene3DRenderItemSource] failed to build surface draw stream for slot %u",
                                       slot.index);
                        return false;
                    }
                } else if (slot.kind == TC_PLOT_ITEM3D_SCATTER) {
                    tcplot::build_plot_scene3d_scatter_draw_stream(*data);
                    if (data->draw_vertex_count == 0) {
                        tc::Log::error("[PlotScene3DRenderItemSource] failed to build scatter draw stream for slot %u",
                                       slot.index);
                        return false;
                    }
                } else if (slot.kind == TC_PLOT_ITEM3D_GRID) {
                    tcplot::build_plot_scene3d_grid_draw_stream(*data, frame);
                    if (data->draw_vertex_count == 0) {
                        tc::Log::error("[PlotScene3DRenderItemSource] failed to build grid draw stream for slot %u",
                                       slot.index);
                        return false;
                    }
                } else if (slot.kind == TC_PLOT_ITEM3D_LINE) {
                    tcplot::build_plot_scene3d_line_draw_stream(*data);
                    if (data->draw_vertex_count == 0) {
                        tc::Log::error("[PlotScene3DRenderItemSource] failed to build line draw stream for slot %u",
                                       slot.index);
                        return false;
                    }
                } else if (slot.kind == TC_PLOT_ITEM3D_WATERFALL) {
                    data->waterfall = slot.waterfall->geometry;
                    data->waterfall_style = slot.waterfall->style;
                    data->profile_colors = slot.waterfall->colors;
                    if (!tcplot::build_plot_scene3d_waterfall_draw_stream(*data))
                        return false;
                }
                slot.published_render_data = std::move(data);
                slot.published_geometry_revision = slot.geometry_revision;
                slot.published_style_revision = slot.style_revision;
            }

            auto payload =
                std::make_shared<const tcplot::PlotScene3DRenderItemPayload>(tcplot::PlotScene3DRenderItemPayload{
                    .item = slot.published_render_data,
                    .frame = frame,
                    .geometry_revision = slot.geometry_revision,
                    .style_revision = slot.style_revision,
                    .render_revision = slot.render_revision,
                });
            const auto* retained_payload = output.retain_adapter_payload(std::move(payload));
            if (!retained_payload) {
                tc::Log::error("[PlotScene3DRenderItemSource] failed to retain item payload");
                return false;
            }
            item.source.adapter_data = reinterpret_cast<uintptr_t>(retained_payload);
            output.items.push_back(item);
            ++counters.producers;
        }
        return true;
    }

    template <typename Result, typename Function>
    Result logged(const char* operation, Result failure, Function&& function) {
        try {
            return function();
        } catch (const std::exception& error) {
            tc::Log::error("RetainedChart3D: %s failed: %s", operation, error.what());
        } catch (...) {
            tc::Log::error("RetainedChart3D: %s failed with an unknown exception", operation);
        }
        return failure;
    }

} // namespace

struct tc_retained_chart3d {
    explicit tc_retained_chart3d(bool spherical = false)
        : value(spherical),
          render_item_source(value) {}
    explicit tc_retained_chart3d(tcplot::GpuHost& host)
        : value(host),
          render_item_source(value) {}
    explicit tc_retained_chart3d(const tc_spherical_coordinate_frame3d& frame)
        : value(true, &frame),
          render_item_source(value) {}
    RetainedChart3D value;
    PlotScene3DRenderItemSource render_item_source;
};

namespace tcplot {

    termin::RenderItemSource& plot_scene3d_render_item_source(tc_retained_chart3d& chart) {
        return chart.render_item_source;
    }

    const PlotScene3DRenderItemPayload* plot_scene3d_render_item_payload(const tc_render_item& item) noexcept {
        if (item.source.domain_id != PLOT_RENDER_ITEM_SOURCE_DOMAIN || item.source.adapter_data == 0 ||
            (item.kind != PLOT_RENDER_ITEM_KIND_SURFACE && item.kind != PLOT_RENDER_ITEM_KIND_SCATTER &&
             item.kind != PLOT_RENDER_ITEM_KIND_GRID && item.kind != PLOT_RENDER_ITEM_KIND_LINE &&
             item.kind != PLOT_RENDER_ITEM_KIND_WATERFALL)) {
            return nullptr;
        }
        const auto* payload = reinterpret_cast<const PlotScene3DRenderItemPayload*>(item.source.adapter_data);
        if (!payload->item) {
            return nullptr;
        }
        const bool kind_matches =
            (item.kind == PLOT_RENDER_ITEM_KIND_SURFACE && payload->item->kind == TC_PLOT_ITEM3D_SURFACE) ||
            (item.kind == PLOT_RENDER_ITEM_KIND_SCATTER && payload->item->kind == TC_PLOT_ITEM3D_SCATTER) ||
            (item.kind == PLOT_RENDER_ITEM_KIND_GRID && payload->item->kind == TC_PLOT_ITEM3D_GRID) ||
            (item.kind == PLOT_RENDER_ITEM_KIND_LINE && payload->item->kind == TC_PLOT_ITEM3D_LINE) ||
            (item.kind == PLOT_RENDER_ITEM_KIND_WATERFALL && payload->item->kind == TC_PLOT_ITEM3D_WATERFALL);
        return kind_matches ? payload : nullptr;
    }

} // namespace tcplot

extern "C" {

tc_retained_chart3d* tc_retained_chart3d_create(void* gpu_host) {
    return logged("create", static_cast<tc_retained_chart3d*>(nullptr), [&] {
        return gpu_host ? new tc_retained_chart3d(*static_cast<tcplot::GpuHost*>(gpu_host)) : new tc_retained_chart3d();
    });
}

tc_retained_chart3d* tc_retained_chart3d_create_spherical(void* gpu_host) {
    return logged("create_spherical", static_cast<tc_retained_chart3d*>(nullptr), [&] {
        auto chart = std::make_unique<tc_retained_chart3d>(true);
        if (gpu_host)
            chart->value.attach(*static_cast<tcplot::GpuHost*>(gpu_host));
        return chart.release();
    });
}

tc_retained_chart3d* tc_retained_chart3d_create_spherical_with_frame(
    void* gpu_host, const tc_spherical_coordinate_frame3d* frame) {
    if (!frame)
        return nullptr;
    return logged("create_spherical_with_frame", static_cast<tc_retained_chart3d*>(nullptr), [&] {
        auto chart = std::make_unique<tc_retained_chart3d>(*frame);
        if (gpu_host)
            chart->value.attach(*static_cast<tcplot::GpuHost*>(gpu_host));
        return chart.release();
    });
}

tc_plot_item3d_handle tc_retained_chart3d_add_spherical_surface(
    tc_retained_chart3d* chart, const double* azimuths, uint32_t columns,
    const double* polar_angles, uint32_t rows, const double* radii,
    int close_azimuth, const tc_surface_item3d_style* style) {
    if (!chart)
        return invalid_item();
    const auto resolved = style ? *style : styles3d::default_surface_style();
    return logged("add_spherical_surface", invalid_item(), [&] {
        return chart->value.add_spherical_surface(azimuths, columns, polar_angles, rows, radii,
                                                  close_azimuth != 0, resolved);
    });
}

int tc_retained_chart3d_spherical_surface_set_radii(
    tc_retained_chart3d* chart, tc_plot_item3d_handle surface, const double* radii, size_t count) {
    if (!chart)
        return 0;
    return logged("spherical_surface_set_radii", 0, [&] {
        return chart->value.set_spherical_radii(surface, radii, count) ? 1 : 0;
    });
}

int tc_retained_chart3d_attach_gpu_host(tc_retained_chart3d* chart, void* gpu_host) {
    if (!chart || !gpu_host) {
        tc::Log::error("RetainedChart3D: attach_gpu_host requires chart and GpuHost");
        return 0;
    }
    return logged("attach_gpu_host", 0, [&] {
        chart->value.attach(*static_cast<tcplot::GpuHost*>(gpu_host));
        return 1;
    });
}

void tc_retained_chart3d_destroy(tc_retained_chart3d* chart) {
    if (!chart)
        return;
    logged("destroy", false, [&] {
        delete chart;
        return true;
    });
}

uint64_t tc_retained_chart3d_scene_id(const tc_retained_chart3d* chart) {
    return chart ? chart->value.scene_id() : 0;
}

size_t tc_retained_chart3d_item_count(const tc_retained_chart3d* chart) {
    return chart ? chart->value.item_count() : 0;
}

int tc_retained_chart3d_item_is_valid(const tc_retained_chart3d* chart, tc_plot_item3d_handle item) {
    return chart && chart->value.valid(item) ? 1 : 0;
}

int tc_retained_chart3d_item_snapshot(const tc_retained_chart3d* chart,
                                      tc_plot_item3d_handle item,
                                      tc_plot_item3d_snapshot* snapshot) {
    return chart && snapshot && chart->value.snapshot(item, *snapshot) ? 1 : 0;
}

int tc_retained_chart3d_destroy_item(tc_retained_chart3d* chart, tc_plot_item3d_handle item) {
    return chart && chart->value.destroy(item) ? 1 : 0;
}

void tc_retained_chart3d_clear_data(tc_retained_chart3d* chart) {
    if (chart)
        chart->value.clear_data();
}

tc_plot_item3d_handle tc_retained_chart3d_add_surface(tc_retained_chart3d* chart,
                                                      const double* x,
                                                      const double* y,
                                                      const double* z,
                                                      uint32_t rows,
                                                      uint32_t columns,
                                                      const tc_surface_item3d_style* style) {
    if (!chart)
        return invalid_item();
    const auto resolved = style ? *style : styles3d::default_surface_style();
    return logged("add_surface", invalid_item(), [&] {
        return chart->value.add_surface(resolved, [&](const auto& current) {
            return copy_surface(x, y, z, rows, columns, current);
        });
    });
}

int tc_retained_chart3d_surface_set_data(tc_retained_chart3d* chart,
                                         tc_plot_item3d_handle surface,
                                         const double* x,
                                         const double* y,
                                         const double* z,
                                         uint32_t rows,
                                         uint32_t columns) {
    if (!chart)
        return 0;
    return logged("surface_set_data", 0, [&] {
        return chart->value.set_surface_data(surface, [&](const auto& current) {
            return copy_surface(x, y, z, rows, columns, current);
        }) ? 1 : 0;
    });
}

tc_surface_item3d_style tc_plot_mesh_default_style3d(void) {
    return styles3d::default_mesh_style();
}

tc_plot_item3d_handle tc_retained_chart3d_add_mesh(
    tc_retained_chart3d* chart, const tc_plot_grid_view* grid, const tc_surface_item3d_style* style) {
    return logged("add_mesh", invalid_item(), [&] {
        if (!chart || !grid)
            throw std::invalid_argument("a mesh requires a chart and a grid");
        const auto resolved = style ? *style : tc_plot_mesh_default_style3d();
        if (!tcplot::detail::is_mesh(resolved.wireframe))
            throw std::invalid_argument("add_mesh requires a mesh mode");
        return chart->value.add_surface(resolved, [&](const auto& current) {
            return tcplot::detail::expand_surface_grid(tcplot::grid_view(*grid), current);
        });
    });
}

int tc_retained_chart3d_surface_set_grid_data(
    tc_retained_chart3d* chart, tc_plot_item3d_handle surface, const tc_plot_grid_view* grid) {
    return logged("surface_set_grid_data", 0, [&] {
        if (!chart || !grid || !chart->value.set_surface_data(surface, [&](const auto& current) {
                return tcplot::detail::expand_surface_grid(tcplot::grid_view(*grid), current);
            }))
            throw std::invalid_argument("expected a live Cartesian surface and a grid");
        return 1;
    });
}

tc_waterfall_item3d_style tc_plot_waterfall_default_style3d(void) {
    return styles3d::default_waterfall_style();
}

tc_plot_item3d_handle tc_retained_chart3d_add_waterfall(
    tc_retained_chart3d* chart, const tc_plot_grid_view* grid, const tc_plot_profile_selection* selection,
    const tc_waterfall_item3d_style* style) {
    return logged("add_waterfall", invalid_item(), [&] {
        if (!chart || !grid)
            throw std::invalid_argument("a waterfall requires a chart and a grid");
        return chart->value.add_waterfall(tcplot::grid_view(*grid),
                                          selection ? tcplot::profile_selection(*selection) : tcplot::ProfileSelection{},
                                          style ? *style : tc_plot_waterfall_default_style3d());
    });
}

int tc_retained_chart3d_waterfall_set_data(
    tc_retained_chart3d* chart, tc_plot_item3d_handle item, const tc_plot_grid_view* grid,
    const tc_plot_profile_selection* selection) {
    return logged("waterfall_set_data", 0, [&] {
        if (!chart || !grid)
            throw std::invalid_argument("a waterfall requires a chart and a grid");
        chart->value.set_waterfall_data(item, tcplot::grid_view(*grid), selection);
        return 1;
    });
}

int tc_retained_chart3d_waterfall_set_selection(
    tc_retained_chart3d* chart, tc_plot_item3d_handle item, const tc_plot_profile_selection* selection) {
    return logged("waterfall_set_selection", 0, [&] {
        if (!chart || !selection)
            throw std::invalid_argument("a waterfall requires a chart and a selection");
        chart->value.set_waterfall_selection(item, tcplot::profile_selection(*selection));
        return 1;
    });
}

int tc_retained_chart3d_waterfall_set_style(
    tc_retained_chart3d* chart, tc_plot_item3d_handle item, const tc_waterfall_item3d_style* style) {
    return logged("waterfall_set_style", 0, [&] {
        if (!chart || !style)
            throw std::invalid_argument("a waterfall requires a chart and a style");
        chart->value.set_waterfall_style(item, *style);
        return 1;
    });
}

int tc_retained_chart3d_waterfall_get_style(
    const tc_retained_chart3d* chart, tc_plot_item3d_handle item, tc_waterfall_item3d_style* style) {
    return logged("waterfall_get_style", 0, [&] {
        if (!chart || !style)
            throw std::invalid_argument("a waterfall requires a chart and an output style");
        *style = chart->value.waterfall_style(item);
        return 1;
    });
}

int tc_retained_chart3d_waterfall_set_colors(
    tc_retained_chart3d* chart, tc_plot_item3d_handle item, const tc_visual_color4f* colors, size_t count) {
    return logged("waterfall_set_colors", 0, [&] {
        if (!chart)
            throw std::invalid_argument("a waterfall requires a chart");
        chart->value.set_waterfall_colors(item, tcplot::checked_plot_span(colors, count));
        return 1;
    });
}

int tc_retained_chart3d_surface_set_style(tc_retained_chart3d* chart,
                                          tc_plot_item3d_handle surface,
                                          const tc_surface_item3d_style* style) {
    if (!chart || !style)
        return 0;
    return logged("surface_set_style", 0, [&] { return chart->value.set_surface_style(surface, *style) ? 1 : 0; });
}

int tc_retained_chart3d_surface_get_style(const tc_retained_chart3d* chart,
                                          tc_plot_item3d_handle surface,
                                          tc_surface_item3d_style* style) {
    return chart && style && chart->value.surface_style(surface, *style) ? 1 : 0;
}

tc_plot_item3d_handle tc_retained_chart3d_add_scatter(tc_retained_chart3d* chart,
                                                      const double* x,
                                                      const double* y,
                                                      const double* z,
                                                      size_t count,
                                                      const tc_scatter_item3d_style* style) {
    if (!chart)
        return invalid_item();
    const auto resolved = style ? *style : styles3d::default_scatter_style();
    return logged("add_scatter", invalid_item(), [&] { return chart->value.add_scatter(x, y, z, count, resolved); });
}

int tc_retained_chart3d_scatter_set_data(tc_retained_chart3d* chart,
                                         tc_plot_item3d_handle scatter,
                                         const double* x,
                                         const double* y,
                                         const double* z,
                                         size_t count) {
    if (!chart)
        return 0;
    return logged(
        "scatter_set_data", 0, [&] { return chart->value.set_scatter_data(scatter, x, y, z, count) ? 1 : 0; });
}

int tc_retained_chart3d_scatter_set_style(tc_retained_chart3d* chart,
                                          tc_plot_item3d_handle scatter,
                                          const tc_scatter_item3d_style* style) {
    if (!chart || !style)
        return 0;
    return logged("scatter_set_style", 0, [&] { return chart->value.set_scatter_style(scatter, *style) ? 1 : 0; });
}

int tc_retained_chart3d_scatter_get_style(const tc_retained_chart3d* chart,
                                          tc_plot_item3d_handle scatter,
                                          tc_scatter_item3d_style* style) {
    return chart && style && chart->value.scatter_style(scatter, *style) ? 1 : 0;
}

tc_plot_item3d_handle tc_retained_chart3d_add_line(tc_retained_chart3d* chart,
                                                   const double* x,
                                                   const double* y,
                                                   const double* z,
                                                   size_t count,
                                                   const tc_line_item3d_style* style) {
    if (!chart)
        return invalid_item();
    const auto resolved = style ? *style : styles3d::default_line_style();
    return logged("add_line", invalid_item(), [&] { return chart->value.add_line(x, y, z, count, resolved); });
}

int tc_retained_chart3d_line_set_data(tc_retained_chart3d* chart,
                                      tc_plot_item3d_handle line,
                                      const double* x,
                                      const double* y,
                                      const double* z,
                                      size_t count) {
    if (!chart)
        return 0;
    return logged("line_set_data", 0, [&] { return chart->value.set_line_data(line, x, y, z, count) ? 1 : 0; });
}

int tc_retained_chart3d_line_set_style(tc_retained_chart3d* chart,
                                       tc_plot_item3d_handle line,
                                       const tc_line_item3d_style* style) {
    if (!chart || !style)
        return 0;
    return logged("line_set_style", 0, [&] { return chart->value.set_line_style(line, *style) ? 1 : 0; });
}

int tc_retained_chart3d_line_get_style(const tc_retained_chart3d* chart,
                                       tc_plot_item3d_handle line,
                                       tc_line_item3d_style* style) {
    return chart && style && chart->value.line_style(line, *style) ? 1 : 0;
}

tc_plot_item3d_handle tc_retained_chart3d_add_grid(tc_retained_chart3d* chart, const tc_grid_item3d_style* style) {
    if (!chart)
        return invalid_item();
    const auto resolved = style ? *style : styles3d::default_grid_style();
    return logged("add_grid", invalid_item(), [&] { return chart->value.add_grid(resolved); });
}

int tc_retained_chart3d_grid_set_style(tc_retained_chart3d* chart,
                                       tc_plot_item3d_handle grid,
                                       const tc_grid_item3d_style* style) {
    if (!chart || !style)
        return 0;
    return logged("grid_set_style", 0, [&] { return chart->value.set_grid_style(grid, *style) ? 1 : 0; });
}

int tc_retained_chart3d_grid_get_style(const tc_retained_chart3d* chart,
                                       tc_plot_item3d_handle grid,
                                       tc_grid_item3d_style* style) {
    return chart && style && chart->value.grid_style(grid, *style) ? 1 : 0;
}

tc_plot_item3d_handle tc_retained_chart3d_grid_part(const tc_retained_chart3d* chart) {
    return chart ? chart->value.grid_part() : invalid_item();
}

int tc_retained_chart3d_set_grid_part(tc_retained_chart3d* chart, tc_plot_item3d_handle grid) {
    return chart && chart->value.set_grid_part(grid) ? 1 : 0;
}

int tc_retained_chart3d_set_colorbar(tc_retained_chart3d* chart,
                                     tc_plot_item3d_handle surface,
                                     const char* label,
                                     const tc_colorbar3d_style* style) {
    if (!chart)
        return 0;
    const tc_colorbar3d_style resolved = style ? *style : styles3d::default_colorbar_style();
    return logged("set_colorbar", 0, [&] {
        return chart->value.set_colorbar(surface, label ? label : "", resolved) ? 1 : 0;
    });
}

void tc_retained_chart3d_clear_colorbar(tc_retained_chart3d* chart) {
    if (chart)
        chart->value.clear_colorbar();
}

void tc_retained_chart3d_set_axis_labels(tc_retained_chart3d* chart,
                                         const char* x_label,
                                         const char* y_label,
                                         const char* z_label) {
    if (!chart)
        return;
    chart->value.set_axis_labels(x_label ? x_label : "", y_label ? y_label : "", z_label ? z_label : "");
}

int tc_retained_chart3d_set_axis_display_offset(tc_retained_chart3d* chart, tc_plot_axis3d axis, double offset) {
    return logged("set_axis_display_offset", 0, [&] {
        if (!chart)
            throw std::invalid_argument("chart must not be null");
        chart->value.set_axis_display_offset(axis, offset);
        return 1;
    });
}

int tc_retained_chart3d_get_axis_display_offset(const tc_retained_chart3d* chart, tc_plot_axis3d axis, double* offset) {
    return logged("get_axis_display_offset", 0, [&] {
        if (!chart || !offset)
            throw std::invalid_argument("chart and output offset must not be null");
        *offset = chart->value.axis_display_offset(axis);
        return 1;
    });
}

int tc_retained_chart3d_set_axis_tick_label(tc_retained_chart3d* chart, tc_plot_axis3d axis, double value,
                                          const char* label) {
    return logged("set_axis_tick_label", 0, [&] {
        if (!chart)
            throw std::invalid_argument("chart must not be null");
        chart->value.set_axis_tick_label(axis, value, label);
        return 1;
    });
}

int tc_retained_chart3d_clear_axis_tick_labels(tc_retained_chart3d* chart, tc_plot_axis3d axis) {
    return logged("clear_axis_tick_labels", 0, [&] {
        if (!chart)
            throw std::invalid_argument("chart must not be null");
        chart->value.clear_axis_tick_labels(axis);
        return 1;
    });
}

int tc_retained_chart3d_set_background_color(tc_retained_chart3d* chart, tc_visual_color4f color) {
    return logged("set_background_color", 0, [&] {
        if (!chart)
            throw std::invalid_argument("chart must not be null");
        chart->value.set_background_color(color);
        return 1;
    });
}

int tc_retained_chart3d_get_background_color(const tc_retained_chart3d* chart, tc_visual_color4f* color) {
    return logged("get_background_color", 0, [&] {
        if (!chart || !color)
            throw std::invalid_argument("chart and output color must not be null");
        *color = chart->value.background_color();
        return 1;
    });
}

int tc_retained_chart3d_set_surface_shading(tc_retained_chart3d* chart, int enabled, float strength) {
    if (!chart)
        return 0;
    return logged("set_surface_shading", 0, [&] {
        chart->value.set_shading(enabled != 0, strength);
        return 1;
    });
}

int tc_retained_chart3d_set_light_direction(tc_retained_chart3d* chart, float x, float y, float z) {
    if (!chart)
        return 0;
    return logged("set_light_direction", 0, [&] {
        chart->value.set_light(x, y, z);
        return 1;
    });
}

int tc_retained_chart3d_set_axis_scale(tc_retained_chart3d* chart, float x, float y, float z) {
    if (!chart)
        return 0;
    return logged("set_axis_scale", 0, [&] {
        chart->value.set_axis_scale(x, y, z);
        return 1;
    });
}

int tc_retained_chart3d_set_msaa_samples(tc_retained_chart3d* chart, int samples) {
    if (!chart)
        return 0;
    return logged("set_msaa_samples", 0, [&] {
        chart->value.set_msaa_samples(samples);
        return 1;
    });
}

int tc_retained_chart3d_msaa_samples(const tc_retained_chart3d* chart) {
    return chart ? chart->value.msaa_samples() : 0;
}

int tc_retained_chart3d_get_camera(const tc_retained_chart3d* chart, tc_orbit_camera3d_state* state) {
    if (!chart || !state)
        return 0;
    *state = chart->value.camera_state();
    return 1;
}

int tc_retained_chart3d_set_camera(tc_retained_chart3d* chart, const tc_orbit_camera3d_state* state) {
    if (!chart || !state)
        return 0;
    return logged("set_camera", 0, [&] {
        chart->value.set_camera(*state);
        return 1;
    });
}

void tc_retained_chart3d_fit_camera(tc_retained_chart3d* chart) {
    if (chart)
        chart->value.fit_camera();
}

void tc_retained_chart3d_reset_camera(tc_retained_chart3d* chart) {
    if (chart)
        chart->value.reset_camera();
}

void tc_retained_chart3d_set_isometric_camera(tc_retained_chart3d* chart) {
    if (chart)
        chart->value.set_isometric_camera();
}

int tc_retained_chart3d_pointer_down(tc_retained_chart3d* chart, float x, float y, int button) {
    return chart && chart->value.pointer_down(x, y, button) ? 1 : 0;
}

void tc_retained_chart3d_pointer_move(tc_retained_chart3d* chart, float x, float y) {
    if (chart)
        chart->value.pointer_move(x, y);
}

void tc_retained_chart3d_pointer_up(tc_retained_chart3d* chart, float, float, int) {
    if (chart)
        chart->value.pointer_up();
}

int tc_retained_chart3d_wheel(tc_retained_chart3d* chart, float, float, float delta) {
    return chart && chart->value.wheel(delta) ? 1 : 0;
}

uint32_t tc_retained_chart3d_render(tc_retained_chart3d* chart, int width, int height) {
    if (!chart)
        return 0;
    return logged("render", uint32_t{0}, [&] { return chart->value.render(width, height); });
}

void tc_retained_chart3d_release_gpu(tc_retained_chart3d* chart) {
    if (!chart)
        return;
    logged("release_gpu", false, [&] {
        chart->value.release_gpu();
        return true;
    });
}

void tc_retained_chart3d_detach_gpu_host(tc_retained_chart3d* chart) {
    if (!chart)
        return;
    logged("detach_gpu_host", false, [&] {
        chart->value.detach_gpu_host();
        return true;
    });
}

} // extern "C"

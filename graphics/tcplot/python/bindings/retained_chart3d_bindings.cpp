#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>

#include <memory>
#include <optional>
#include <stdexcept>

#include <tgfx2/font_atlas.hpp>
#include <tgfx2/graphics_host.hpp>
#include <tgfx2/handles.hpp>

#include "conversion_helpers.hpp"
#include "scientific_chart3d_bindings.hpp"
#include <termin/camera/camera_projection.hpp>
#include "tcplot/gpu_host.hpp"
#include "tcplot/retained_chart3d.h"
#include "tcplot/styles.hpp"

namespace nb = nanobind;

namespace tcplot_bindings {

    namespace {

        class PythonRetainedChart3D {
        public:
            PythonRetainedChart3D()
                : chart_(tc_retained_chart3d_create(nullptr)) {
                if (!chart_) {
                    throw std::runtime_error("failed to create detached RetainedChart3D");
                }
            }

            ~PythonRetainedChart3D() {
                if (chart_) {
                    tc_retained_chart3d_destroy(chart_);
                    chart_ = nullptr;
                }
                gpu_host_.reset();
            }

            PythonRetainedChart3D(const PythonRetainedChart3D&) = delete;
            PythonRetainedChart3D& operator=(const PythonRetainedChart3D&) = delete;

            tc_plot_item3d_handle add_line(nb::ndarray<double, nb::c_contig, nb::device::cpu> x,
                                           nb::ndarray<double, nb::c_contig, nb::device::cpu> y,
                                           nb::ndarray<double, nb::c_contig, nb::device::cpu> z,
                                           nb::object color,
                                           float thickness) {
                require_equal_xyz(x, y, z);
                const auto resolved = resolve_color(color, 0);
                const tc_line_item3d_style style{resolved.r, resolved.g, resolved.b, resolved.a, thickness};
                return require_handle(
                    tc_retained_chart3d_add_line(chart_, x.data(), y.data(), z.data(), x.size(), &style));
            }

            tc_plot_item3d_handle add_scatter(nb::ndarray<double, nb::c_contig, nb::device::cpu> x,
                                              nb::ndarray<double, nb::c_contig, nb::device::cpu> y,
                                              nb::ndarray<double, nb::c_contig, nb::device::cpu> z,
                                              nb::object color,
                                              float size) {
                require_equal_xyz(x, y, z);
                const auto resolved = resolve_color(color, 1);
                const tc_scatter_item3d_style style{resolved.r, resolved.g, resolved.b, resolved.a, size};
                return require_handle(
                    tc_retained_chart3d_add_scatter(chart_, x.data(), y.data(), z.data(), x.size(), &style));
            }

            tc_plot_item3d_handle add_flat_surface(nb::ndarray<double, nb::c_contig, nb::device::cpu> x,
                                              nb::ndarray<double, nb::c_contig, nb::device::cpu> y,
                                              nb::ndarray<double, nb::c_contig, nb::device::cpu> z,
                                              std::uint32_t rows,
                                              std::uint32_t columns,
                                              nb::object color,
                                              tcplot::SurfaceColorMap colormap,
                                              bool wireframe) {
                require_equal_xyz(x, y, z);
                if (x.size() != static_cast<std::size_t>(rows) * columns) {
                    throw std::invalid_argument("surface dimensions do not match the flat arrays");
                }
                const auto resolved = resolve_color(color, 2);
                tc_surface_item3d_style style{};
                style.color_r = resolved.r;
                style.color_g = resolved.g;
                style.color_b = resolved.b;
                style.color_a = resolved.a;
                style.colormap = static_cast<std::uint32_t>(colormap);
                style.wireframe = wireframe ? 1u : 0u;
                style.surface_grid_row_step = 8;
                style.surface_grid_col_step = 8;
                style.surface_grid_width_px = 1.5f;
                style.surface_grid_r = 0.05f;
                style.surface_grid_g = 0.05f;
                style.surface_grid_b = 0.05f;
                style.surface_grid_a = 1.0f;
                return add_surface({x.data(), x.size()}, {y.data(), y.size()}, {z.data(), z.size()}, rows, columns, style);
            }

            tc_plot_item3d_handle add_surface(std::span<const double> x, std::span<const double> y,
                                             std::span<const double> z, uint32_t rows, uint32_t columns,
                                             const tc_surface_item3d_style& style) {
                return require_handle(
                    tc_retained_chart3d_add_surface(chart_, x.data(), y.data(), z.data(), rows, columns, &style));
            }

            tc_plot_item3d_handle add_mesh(const tc_plot_grid_view& grid, const tc_surface_item3d_style& style) {
                return require_handle(tc_retained_chart3d_add_mesh(chart_, &grid, &style));
            }

            bool surface_style(tc_plot_item3d_handle item, tc_surface_item3d_style& style) const {
                return tc_retained_chart3d_surface_get_style(chart_, item, &style) != 0;
            }

            bool set_surface_style(tc_plot_item3d_handle item, const tc_surface_item3d_style& style) {
                return tc_retained_chart3d_surface_set_style(chart_, item, &style) != 0;
            }

            bool set_surface_grid_data(tc_plot_item3d_handle item, const tc_plot_grid_view& grid) {
                return tc_retained_chart3d_surface_set_grid_data(chart_, item, &grid) != 0;
            }

            bool set_surface_data(tc_plot_item3d_handle item, std::span<const double> x,
                                  std::span<const double> y, std::span<const double> z,
                                  uint32_t rows, uint32_t columns) {
                return tc_retained_chart3d_surface_set_data(chart_, item, x.data(), y.data(), z.data(), rows, columns);
            }

            tc_plot_item3d_handle add_waterfall(const tc_plot_grid_view& grid,
                                               const tc_plot_profile_selection& selection,
                                               const tc_waterfall_item3d_style& style) {
                return require_handle(tc_retained_chart3d_add_waterfall(chart_, &grid, &selection, &style));
            }

            bool set_waterfall_data(tc_plot_item3d_handle item, const tc_plot_grid_view& grid,
                                    const tc_plot_profile_selection* selection) {
                return tc_retained_chart3d_waterfall_set_data(chart_, item, &grid, selection) != 0;
            }

            bool set_waterfall_selection(tc_plot_item3d_handle item, const tc_plot_profile_selection& selection) {
                return tc_retained_chart3d_waterfall_set_selection(chart_, item, &selection) != 0;
            }

            bool waterfall_style(tc_plot_item3d_handle item, tc_waterfall_item3d_style& style) const {
                return tc_retained_chart3d_waterfall_get_style(chart_, item, &style) != 0;
            }

            bool set_waterfall_style(tc_plot_item3d_handle item, const tc_waterfall_item3d_style& style) {
                return tc_retained_chart3d_waterfall_set_style(chart_, item, &style) != 0;
            }

            bool set_waterfall_colors(tc_plot_item3d_handle item, std::span<const tc_visual_color4f> colors) {
                return tc_retained_chart3d_waterfall_set_colors(chart_, item, colors.data(), colors.size()) != 0;
            }

            void set_colorbar(tc_plot_item3d_handle surface,
                              const std::string& label,
                              std::uint32_t tick_count,
                              float width_px,
                              float height_ratio) {
                const tc_colorbar3d_style style{
                    tick_count,
                    width_px,
                    height_ratio,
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
                require_success(tc_retained_chart3d_set_colorbar(chart_, surface, label.c_str(), &style),
                                "set_colorbar");
            }

            void clear_colorbar() {
                tc_retained_chart3d_clear_colorbar(chart_);
            }

            bool destroy_item(tc_plot_item3d_handle item) {
                return tc_retained_chart3d_destroy_item(chart_, item) != 0;
            }

            void set_axis_labels(const std::string& x, const std::string& y, const std::string& z) {
                tc_retained_chart3d_set_axis_labels(chart_, x.c_str(), y.c_str(), z.c_str());
            }

            void set_axis_scale(float x, float y, float z) {
                require_success(tc_retained_chart3d_set_axis_scale(chart_, x, y, z), "set_axis_scale");
            }

            tc_orbit_camera3d_state camera() const {
                tc_orbit_camera3d_state state{};
                require_success(tc_retained_chart3d_get_camera(chart_, &state), "get_camera");
                return state;
            }

            void set_camera(const tc_orbit_camera3d_state& state) {
                require_success(tc_retained_chart3d_set_camera(chart_, &state), "set_camera");
            }

            void fit_camera() {
                tc_retained_chart3d_fit_camera(chart_);
            }

            void reset_camera() {
                tc_retained_chart3d_reset_camera(chart_);
            }

            void set_isometric_camera() {
                tc_retained_chart3d_set_isometric_camera(chart_);
            }

            tcplot::SrgbColor background_color() const {
                tc_visual_color4f color{};
                require_success(tc_retained_chart3d_get_background_color(chart_, &color),
                                "get_background_color");
                return {color.r, color.g, color.b, color.a};
            }

            void set_background_color(tcplot::SrgbColor color) {
                require_success(tc_retained_chart3d_set_background_color(
                                    chart_, {color.r, color.g, color.b, color.a}),
                                "set_background_color");
            }

            void set_axis_display_offset(tc_plot_axis3d axis, double offset) {
                require_success(tc_retained_chart3d_set_axis_display_offset(chart_, axis, offset),
                                "set_axis_display_offset");
            }

            double get_axis_display_offset(tc_plot_axis3d axis) const {
                double offset = 0.0;
                require_success(tc_retained_chart3d_get_axis_display_offset(chart_, axis, &offset),
                                "get_axis_display_offset");
                return offset;
            }

            void set_axis_tick_label(tc_plot_axis3d axis, double value,
                                     const std::optional<std::string>& label) {
                require_success(tc_retained_chart3d_set_axis_tick_label(
                                    chart_, axis, value, label ? label->c_str() : nullptr),
                                "set_axis_tick_label");
            }

            void clear_axis_tick_labels(tc_plot_axis3d axis) {
                require_success(tc_retained_chart3d_clear_axis_tick_labels(chart_, axis),
                                "clear_axis_tick_labels");
            }

            void set_surface_shading(bool enabled, float strength) {
                require_success(tc_retained_chart3d_set_surface_shading(chart_, enabled ? 1 : 0, strength),
                                "set_surface_shading");
            }

            void set_light_direction(float x, float y, float z) {
                require_success(tc_retained_chart3d_set_light_direction(chart_, x, y, z), "set_light_direction");
            }

            bool pointer_down(float x, float y, int button) {
                return tc_retained_chart3d_pointer_down(chart_, x, y, button) != 0;
            }

            void pointer_move(float x, float y) {
                tc_retained_chart3d_pointer_move(chart_, x, y);
            }

            void pointer_up(float x, float y, int button) {
                tc_retained_chart3d_pointer_up(chart_, x, y, button);
            }

            bool wheel(float x, float y, float delta) {
                return tc_retained_chart3d_wheel(chart_, x, y, delta) != 0;
            }

            tgfx::TextureHandle render(tgfx::GraphicsHost& graphics, tgfx::FontAtlas& font, int width, int height) {
                attach(graphics, font);
                tgfx::TextureHandle result{};
                result.id = tc_retained_chart3d_render(chart_, width, height);
                if (!result) {
                    throw std::runtime_error("RetainedChart3D render failed");
                }
                return result;
            }

            void release_gpu() {
                tc_retained_chart3d_detach_gpu_host(chart_);
                gpu_host_.reset();
                graphics_ = nullptr;
                font_ = nullptr;
            }

        private:
            template <typename Array> static void require_equal_xyz(const Array& x, const Array& y, const Array& z) {
                if (x.size() != y.size() || x.size() != z.size()) {
                    throw std::invalid_argument("x, y and z arrays must have equal size");
                }
            }

            static tcplot::SrgbColor resolve_color(nb::object color, std::uint32_t index) {
                if (!color.is_none())
                    return color_from_obj(color);
                return tcplot::styles::cycle_color(index);
            }

            static tc_plot_item3d_handle require_handle(tc_plot_item3d_handle item) {
                if (item.scene_id == 0) {
                    throw std::runtime_error("RetainedChart3D item creation failed");
                }
                return item;
            }

            static void require_success(int result, const char* operation) {
                if (!result) {
                    throw std::runtime_error(std::string("RetainedChart3D ") + operation + " failed");
                }
            }

            void attach(tgfx::GraphicsHost& graphics, tgfx::FontAtlas& font) {
                if (graphics_ == &graphics && font_ == &font)
                    return;
                auto next_host = std::make_unique<tcplot::GpuHost>(graphics, font);
                require_success(tc_retained_chart3d_attach_gpu_host(chart_, next_host.get()), "attach_gpu_host");
                gpu_host_ = std::move(next_host);
                graphics_ = &graphics;
                font_ = &font;
            }

            std::unique_ptr<tcplot::GpuHost> gpu_host_;
            tc_retained_chart3d* chart_ = nullptr;
            tgfx::GraphicsHost* graphics_ = nullptr;
            tgfx::FontAtlas* font_ = nullptr;
        };

    } // namespace

    void bind_retained_chart3d(nb::module_& m) {
        nb::enum_<tcplot::SurfaceColorMap>(m, "SurfaceColorMap")
            .value("Jet", tcplot::SurfaceColorMap::Jet)
            .value("Viridis", tcplot::SurfaceColorMap::Viridis)
            .value("Plasma", tcplot::SurfaceColorMap::Plasma)
            .value("Grayscale", tcplot::SurfaceColorMap::Grayscale)
            .value("CoolWarm", tcplot::SurfaceColorMap::CoolWarm)
            .value("Solid", tcplot::SurfaceColorMap::Solid);

        nb::class_<tc_orbit_camera3d_state>(m, "OrbitCameraState3D")
            .def(nb::init<>())
            .def_rw("target_x", &tc_orbit_camera3d_state::target_x)
            .def_rw("target_y", &tc_orbit_camera3d_state::target_y)
            .def_rw("target_z", &tc_orbit_camera3d_state::target_z)
            .def_rw("distance", &tc_orbit_camera3d_state::distance)
            .def_rw("azimuth", &tc_orbit_camera3d_state::azimuth)
            .def_rw("elevation", &tc_orbit_camera3d_state::elevation)
            .def_rw("fov_y", &tc_orbit_camera3d_state::fov_y)
            .def_rw("near_clip", &tc_orbit_camera3d_state::near_clip)
            .def_rw("far_clip", &tc_orbit_camera3d_state::far_clip)
            .def_rw("ortho_size", &tc_orbit_camera3d_state::ortho_size)
            .def_prop_rw("projection_type",
                         [](const tc_orbit_camera3d_state& state) {
                             return static_cast<termin::CameraProjection>(state.projection_type);
                         },
                         [](tc_orbit_camera3d_state& state, termin::CameraProjection projection) {
                             state.projection_type = static_cast<tc_camera_projection3d>(projection);
                         });

        nb::enum_<tc_plot_axis3d>(m, "PlotAxis3D")
            .value("X", TC_PLOT_AXIS3D_X)
            .value("Y", TC_PLOT_AXIS3D_Y)
            .value("Z", TC_PLOT_AXIS3D_Z)
            .value("Radius", TC_PLOT_AXIS3D_RADIUS);

        nb::class_<tc_plot_item3d_handle>(m, "PlotItem3DHandle")
            .def(nb::init<uint64_t, uint32_t, uint32_t>())
            .def_prop_ro("scene_id", [](const tc_plot_item3d_handle& value) { return value.scene_id; })
            .def_prop_ro("index", [](const tc_plot_item3d_handle& value) { return value.index; })
            .def_prop_ro("generation", [](const tc_plot_item3d_handle& value) { return value.generation; });

        nb::class_<PythonRetainedChart3D> chart(m, "RetainedChart3D");
        bind_scientific_chart3d(chart, [](PythonRetainedChart3D& self) -> auto& { return self; });
        chart
            .def(nb::init<>())
            .def_prop_rw("camera", &PythonRetainedChart3D::camera, &PythonRetainedChart3D::set_camera)
            .def("fit_camera", &PythonRetainedChart3D::fit_camera)
            .def("reset_camera", &PythonRetainedChart3D::reset_camera)
            .def("set_isometric_camera", &PythonRetainedChart3D::set_isometric_camera)
            .def_prop_rw("background_color", &PythonRetainedChart3D::background_color,
                         &PythonRetainedChart3D::set_background_color)
            .def("add_line",
                 &PythonRetainedChart3D::add_line,
                 nb::arg("x"),
                 nb::arg("y"),
                 nb::arg("z"),
                 nb::arg("color") = nb::none(),
                 nb::arg("thickness") = 1.5f)
            .def("add_scatter",
                 &PythonRetainedChart3D::add_scatter,
                 nb::arg("x"),
                 nb::arg("y"),
                 nb::arg("z"),
                 nb::arg("color") = nb::none(),
                 nb::arg("size") = 4.0f)
            .def("add_surface",
                 &PythonRetainedChart3D::add_flat_surface,
                 nb::arg("x"),
                 nb::arg("y"),
                 nb::arg("z"),
                 nb::arg("rows"),
                 nb::arg("columns"),
                 nb::arg("color") = nb::none(),
                 nb::arg("colormap") = tcplot::SurfaceColorMap::Jet,
                 nb::arg("wireframe") = false)
            .def("set_colorbar",
                 &PythonRetainedChart3D::set_colorbar,
                 nb::arg("surface"),
                 nb::arg("label") = "",
                 nb::arg("tick_count") = 5,
                 nb::arg("width_px") = 18.0f,
                 nb::arg("height_ratio") = 0.62f)
            .def("clear_colorbar", &PythonRetainedChart3D::clear_colorbar)
            .def("destroy_item", &PythonRetainedChart3D::destroy_item)
            .def("set_axis_labels", &PythonRetainedChart3D::set_axis_labels)
            .def("set_axis_scale", &PythonRetainedChart3D::set_axis_scale)
            .def("set_axis_display_offset", &PythonRetainedChart3D::set_axis_display_offset,
                 nb::arg("axis"), nb::arg("offset"))
            .def("get_axis_display_offset", &PythonRetainedChart3D::get_axis_display_offset,
                 nb::arg("axis"))
            .def("set_axis_tick_label", &PythonRetainedChart3D::set_axis_tick_label,
                 nb::arg("axis"), nb::arg("value"), nb::arg("label").none())
            .def("clear_axis_tick_labels", &PythonRetainedChart3D::clear_axis_tick_labels,
                 nb::arg("axis"))
            .def("set_surface_shading",
                 &PythonRetainedChart3D::set_surface_shading,
                 nb::arg("enabled"),
                 nb::arg("strength") = 0.35f)
            .def("set_light_direction", &PythonRetainedChart3D::set_light_direction)
            .def("pointer_down", &PythonRetainedChart3D::pointer_down)
            .def("pointer_move", &PythonRetainedChart3D::pointer_move)
            .def("pointer_up", &PythonRetainedChart3D::pointer_up)
            .def("wheel", &PythonRetainedChart3D::wheel)
            .def("render",
                 &PythonRetainedChart3D::render,
                 nb::arg("graphics_host"),
                 nb::arg("font"),
                 nb::arg("width"),
                 nb::arg("height"))
            .def("release_gpu", &PythonRetainedChart3D::release_gpu);
    }

} // namespace tcplot_bindings

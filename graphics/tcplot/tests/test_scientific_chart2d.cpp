#include <tcplot/gpu_host.hpp>
#include <tcplot/retained_scene_renderer2d.h>
#include <tcplot/scientific_series2d.hpp>

#include <tgfx2/device_factory.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string_view>

namespace {

    using namespace tcplot;
    using Series = tc_chart_series_handle2d;
    constexpr tc_plot_color2d red{1, 0, 0, 1};
    constexpr tc_plot_color2d green{0, 1, 0, 1};
    constexpr double missing = std::numeric_limits<double>::quiet_NaN();

    void require(bool ok, const char* message) {
        if (!ok)
            throw std::runtime_error(message);
    }

    template <class F>
    void rejected(F f) {
        try {
            f();
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error("invalid input was accepted");
    }

    struct Scene {
        tc_visual_scene_handle handle = tc_visual_scene_create();
        termin::visual::TcVisualScene scene{handle};
        PlotFrame2D frame{{0, 0, 840, 440}, {20, 20, 800, 400}, {-2, 6, -2, 8}, {20, 20, 800, 400}, 1};
        PlotProjection2D projection = create_plot_projection2d(scene, frame).value();
        std::shared_ptr<PolarScale2D> scale = std::make_shared<PolarScale2D>();
        ~Scene() {
            scene.clear();
            destroy_plot_projection2d(projection);
            tc_visual_scene_destroy(handle);
        }
    };

    void series_data() {
        Scene s;
        const auto zeros = PolarScale2D::fit(PlotRange2D{0, 2 * std::numbers::pi, 0, 0}, 0);
        require(zeros.y_min() == 0 && zeros.y_max() > 0, "zero signal must use a nonempty radial scale");
        const double x[]{0, 2, 5}, y[]{-2, 1, 4};
        auto style = tc_plot_stem_default_style2d();
        style.baseline = 1;
        ScientificSeriesItem2D stem(s.projection, tc_plot_stem_data2d{x, y, 3}, style, s.scale);
        const auto middle = s.frame.data_to_pixel(2, 1);
        require(stem.nearest(middle.x, middle.y, 0).value().index == 1, "marker on the baseline was lost");
        const auto arm = s.frame.data_to_pixel(5, 2);
        require(stem.nearest(arm.x, arm.y, 1).value().y == 4, "stem hit must identify original sample");
        style.baseline = -4;
        stem.set_style(style);
        require(stem.data_bounds()->y_min() == -4, "stem bounds missed new baseline");
        style.baseline = missing;
        rejected([&] { stem.set_style(style); });
        rejected([&] { stem.set_data(tc_plot_stem_data2d{nullptr, y, 3}); });
        rejected([&] { stem.set_data(tc_plot_polar_data2d{{x, y, 3}, 0}); });
        require(stem.data_bounds()->y_min() == -4, "failed stem update replaced the data");

        const double mx = 2, my = 5, dx = .25, ex = .75, dy = 1, ey = 2;
        tc_plot_errorbar_data2d error{{&mx, &my, 1}, {&dx, 1}, {&ex, 1}, {&dy, 1}, {&ey, 1}};
        auto whiskers = tc_plot_errorbar_default_style2d();
        whiskers.cap_px = 14;
        ScientificSeriesItem2D measurements(s.projection, error, whiskers, s.scale);
        const auto top = s.frame.data_to_pixel(mx, 7);
        const auto hit = measurements.nearest(top.x + 6, top.y, 0.1f);
        require(hit && hit->index == 0 && hit->x == 2 && hit->y == 5 && hit->x_min == 1.75 &&
                hit->x_max == 2.75 && hit->y_min == 4 && hit->y_max == 7, "incorrect asymmetric error hit");
        whiskers.cap_px = 0;
        measurements.set_style(whiskers);
        require(!measurements.nearest(top.x + 6, top.y, 0.1f), "hidden caps intercepted a point");
        const double bad[]{-1, missing, std::numeric_limits<double>::infinity()};
        for (const double& v : bad) {
            error.y_plus = {&v, 1};
            rejected([&] { measurements.set_data(error); });
        }
        const double max = std::numeric_limits<double>::max();
        error.samples.y = &max;
        error.y_plus = {&max, 1};
        rejected([&] { measurements.set_data(error); });
        require(measurements.data_bounds()->y_max() == 7, "invalid error update lost old extents");
        error = {{x, y, 3}, {&dx, 1}, {}, {}, {}};
        measurements.set_data(error);
        require(measurements.data_bounds()->x_min() == -.25 && measurements.data_bounds()->y_max() == 4,
                "symmetric horizontal errors mismatch");
        error.x_minus = {x, 2};
        rejected([&] { measurements.set_data(error); });

        const double edges[]{0, 1, 3}, samples[]{-1, 0, .5, 1, 2, 3, 4};
        tc_plot_histogram_data2d hist{};
        hist.edges = {edges, 3};
        hist.samples = {samples, 7};
        ScientificSeriesItem2D bars(s.projection, hist, tc_plot_histogram_default_style2d(), s.scale);
        const auto edge = s.frame.data_to_pixel(1, .2);
        require(bars.nearest(edge.x, edge.y, 0).value().index == 1, "internal bin edge should select right bar");
        const auto right = s.frame.data_to_pixel(3, 3);
        require(bars.nearest(right.x, right.y, 0).value().index == 1, "final bin edge should be inclusive");
        const std::uint64_t counts[]{2, 3};
        hist.samples = {};
        hist.counts = counts;
        hist.count = 2;
        hist.normalization = TC_PLOT_HISTOGRAM_DENSITY;
        bars.set_data(hist);
        require(bars.histogram_bins()[0].height == .4 && bars.histogram_bins()[1].height == .3,
                "precomputed unequal-width density mismatch");
        hist.normalization = 99;
        rejected([&] { bars.set_data(hist); });
        require(bars.histogram_bins()[1].count == 3, "bad histogram update was published");

        const double gx[]{0, 1, 4}, gy[]{-1, 2}, field[]{-3, -1, 5, 6, 8, 14};
        const double positions[]{-1, 0, 2};
        tc_plot_cross_sections_data2d sections{{gx, 3, gy, 2, field, 6}, {0, 1, nullptr, 0, positions, 3}};
        ScientificSeriesItem2D slices(s.projection, sections, tc_plot_cross_sections_default_style2d(), s.scale);
        require(slices.profile_count() == 3 && slices.profile(1).y[2] == 8, "interpolated slice is incorrect");
        const tc_plot_profile_style2d hidden{green, 0};
        slices.set_profile(2, "upper", &hidden);
        require(slices.data_bounds()->y_max() == 8, "hidden section contributed to bounds");
        sections.selection.coordinates = &positions[2];
        sections.selection.coordinate_count = 1;
        slices.set_data(sections);
        require(!slices.data_bounds() && slices.profile_count() == 1 && slices.profile(0).name == "upper" &&
                slices.profile(0).style.color.g == 1, "missing profile identity after changing selection");
        const double invalid_positions[]{0, 3};
        sections.selection.coordinates = invalid_positions;
        sections.selection.coordinate_count = 2;
        rejected([&] { slices.set_data(sections); });
        require(slices.profile_count() == 1 && slices.profile(0).coordinate == 2, "partial section replacement");
        sections.selection = {1, 1, nullptr, 0, positions + 2, 1};
        slices.set_data(sections);
        const auto rotated = slices.profile(0);
        require(rotated.style.visible && rotated.x.size() == 2 &&
                std::abs(rotated.y[0] - 1) < 1e-12 && std::abs(rotated.y[1] - 10) < 1e-12,
                "direction switch did not replace sections");

        const double level = 42;
        tc_plot_contour_data2d contours{sections.grid, {&level, 1}, 0};
        ScientificSeriesItem2D isolines(s.projection, contours, tc_plot_contour_default_style2d(), s.scale);
        const auto bounds = isolines.data_bounds().value();
        require(bounds.x_min() == 0 && bounds.x_max() == 4 && bounds.y_min() == -1 && bounds.y_max() == 2,
                "empty level must still fit the entire field");
        contours.levels = {};
        contours.level_count = 8;
        isolines.set_data(contours);
        require(isolines.contour_levels().size() == 8, "automatic contour count mismatch");
        contours.grid.count = 5;
        rejected([&] { isolines.set_data(contours); });
        require(isolines.contour_levels().size() == 8, "invalid grid destroyed prior contours");
    }

    struct Chart {
        GpuHost& host;
        std::unique_ptr<tc_retained_chart2d, decltype(&tc_retained_chart2d_destroy)> owner;
        tc_retained_chart2d* chart;
        std::unique_ptr<tc_retained_scene_renderer2d, decltype(&tc_retained_scene_renderer2d_destroy)> renderer;
        std::vector<float> pixels;
        int width = 560, height = 400;

        explicit Chart(GpuHost& gpu)
            : host(gpu),
              owner(tc_retained_chart2d_create(&gpu, {0, 0, 560, 400}, {-1, 6, -3, 8}, "ui://default-font", 1, nullptr),
                    tc_retained_chart2d_destroy),
              chart(owner.get()),
              renderer(tc_retained_scene_renderer2d_create(&gpu, tc_retained_chart2d_scene(chart)),
                       tc_retained_scene_renderer2d_destroy) {
            require(chart && renderer && tc_retained_scene_renderer2d_set_msaa_samples(renderer.get(), 1),
                    "chart renderer setup failed");
        }

        PlotFrame2D frame() const {
            return PlotProjection2D{tc_retained_chart2d_projection(chart)}.snapshot().value().frame;
        }
        void draw() {
            const auto id = tc_retained_scene_renderer2d_render(renderer.get(), width, height);
            require(id != 0, "plot render failed");
            host.device().wait_idle();
            pixels.resize(4 * width * height);
            require(host.device().read_texture_rgba_float(tgfx::TextureHandle{id}, pixels.data()), "readback failed");
        }
        bool colored(PlotPixelPoint2D p, int channel = 0, int radius = 2) const {
            for (int j = -radius; j <= radius; ++j) {
                for (int i = -radius; i <= radius; ++i) {
                    const int x = static_cast<int>(p.x) + i, y = static_cast<int>(p.y) + j;
                    if (x < 0 || y < 0 || x >= width || y >= height)
                        continue;
                    const float* rgb = pixels.data() + 4 * (y * width + x);
                    if (rgb[channel] > .55f && rgb[(channel + 1) % 3] < .15f && rgb[(channel + 2) % 3] < .15f)
                        return true;
                }
            }
            return false;
        }
        bool at(double x, double y, int channel = 0) const {
            return colored(frame().data_to_pixel(x, y), channel);
        }
        tc_plot_scientific_hit2d hit(Series series, double x, double y) const {
            const auto p = frame().data_to_pixel(x, y);
            tc_plot_scientific_hit2d result{};
            require(tc_retained_chart2d_scientific_nearest(chart, series, p.x, p.y, 1, &result), "expected hit");
            return result;
        }
        tc_chart_series_snapshot2d snapshot(Series series) const {
            tc_chart_series_snapshot2d out{};
            require(tc_retained_chart2d_series_snapshot(chart, series, &out), "missing series");
            return out;
        }
        void remove(Series series) {
            require(tc_retained_chart2d_remove_semantic_series(chart, series) &&
                    !tc_retained_chart2d_series_is_valid(chart, series), "removed series is still live");
        }
        size_t legend_rows() const {
            const auto root = tc_retained_chart2d_part_handle(chart, TC_CHART2D_PART_LEGEND_ROOT);
            return tc_visual_scene_item_child_count(tc_retained_chart2d_scene(chart), root) - 1;
        }
    };

    void discrete_pixels(GpuHost& host) {
        Chart c(host);
        const double edges[]{0, 1, 3, 4};
        const std::uint64_t counts[]{2, 3, 0};
        tc_plot_histogram_data2d hist{};
        hist.edges = {edges, 4};
        hist.counts = counts;
        hist.count = 3;
        const tc_plot_histogram_style2d bars{red, green, 2};
        const auto h = tc_retained_chart2d_add_histogram(c.chart, "Sample", true, &hist, &bars);
        const auto info = c.snapshot(h);
        require(info.kind == TC_CHART_SERIES_HISTOGRAM_2D && info.data_bounds.y_min == 0 &&
                info.data_bounds.x_max == 4 && info.data_bounds.y_max == 3 && c.legend_rows() == 1, "histogram bounds");
        c.draw();
        require(c.at(.1, 1) && c.at(.9, 1) && c.at(1.1, 2.5) && c.at(2.9, 2.5) &&
                !c.at(.8, 2.5) && !c.at(3.2, 1.5) && !c.at(.5, -.2), "histogram fill and widths");
        require(c.at(1, 1, 1) && c.at(2, 0, 1), "histogram outlines missing");
        require(c.hit(h, 1, 1).index == 1 && c.hit(h, 3, 0).index == 2, "wrong bin boundary hit");
        require(c.hit(h, 2, 1).count == 3, "histogram hit lost the original sample count");
        require(tc_retained_chart2d_histogram_bins(c.chart, h, nullptr, 0) == 3, "bin count query failed");
        tc_plot_histogram_bin2d result[3]{};
        require(!tc_retained_chart2d_histogram_bins(c.chart, h, result, 2), "short bin buffer accepted");
        hist.normalization = TC_PLOT_HISTOGRAM_DENSITY;
        require(tc_retained_chart2d_histogram_set_data(c.chart, h, &hist) &&
                tc_retained_chart2d_histogram_bins(c.chart, h, result, 3) == 3 &&
                result[1].height == .3 && result[1].count == 3, "density update failed");
        require(tc_retained_chart2d_series_set_visible(c.chart, h, false) && !c.legend_rows(), "hidden legend");
        c.draw();
        require(!c.at(.5, .2), "hidden histogram still drawn");
        c.remove(h);

        const double x[]{0, 2, 5}, y[]{-2, 1, 4};
        const tc_plot_stem_data2d samples{x, y, 3};
        tc_plot_stem_style2d stems{1, red, green, green, 4, 9, 1};
        const auto s = tc_retained_chart2d_add_stem(c.chart, "Stem", false, &samples, &stems);
        require(!tc_retained_chart2d_histogram_set_data(c.chart, h, &hist) &&
                !tc_retained_chart2d_histogram_set_data(c.chart, s, &hist), "stale or mistyped handle accepted");
        c.draw();
        require(c.at(0, -1) && c.at(5, 3) && c.at(2, 1, 1) && !c.at(1, -.5) && !c.at(3.5, 2.5),
                "stem direction, marker or unintended bridge");
        stems.marker_px = 0;
        stems.baseline = -1;
        require(tc_retained_chart2d_stem_set_style(c.chart, s, &stems), "stem baseline update failed");
        require(tc_retained_chart2d_set_range(c.chart, {-1, 6, -2, 5}), "zoom failed");
        c.draw();
        require(c.at(2, 0) && !c.at(2, 1, 1) && c.hit(s, 2, .5).y == 1, "stem hit after zoom");
        c.remove(s);

        const double mx = 2, my = 5, xm = .25, xp = .75, ym = 1, yp = 2;
        tc_plot_errorbar_data2d errors{{&mx, &my, 1}, {&xm, 1}, {&xp, 1}, {&ym, 1}, {&yp, 1}};
        tc_plot_errorbar_style2d style{red, green, green, 3, 8, 18, 0};
        const auto e = tc_retained_chart2d_add_errorbar(c.chart, "Measurement", false, &errors, &style);
        require(tc_retained_chart2d_fit(c.chart, .2), "error fit failed");
        const auto bounds = c.snapshot(e).data_bounds;
        require(bounds.x_min == 1.75 && bounds.x_max == 2.75 && bounds.y_min == 4 && bounds.y_max == 7, "error fit");
        for (int i = 0; i < 2; ++i) {
            c.draw();
            const auto p = c.frame().data_to_pixel(2, 7);
            require(c.at(2, 5, 1) && c.at(2.5, 5) && c.at(2, 6) &&
                    c.colored({p.x + 7, p.y}, 0, 1) && !c.colored({p.x + 13, p.y}, 0, 1), "error caps at zoom");
            require(c.hit(e, 2, 6).x_max == 2.75, "error hit returned wrong bounds");
            require(tc_retained_chart2d_set_range(c.chart, {-1, 6, -3, 8}), "zoom out failed");
        }
        const auto before = c.pixels;
        const double invalid = -1;
        errors.y_plus = {&invalid, 1};
        require(!tc_retained_chart2d_errorbar_set_data(c.chart, e, &errors), "negative error accepted");
        c.draw();
        require(before == c.pixels, "rejected update changed the frame");
        c.remove(e);
    }

    void field_pixels(GpuHost& host) {
        Chart c(host);
        require(tc_retained_chart2d_set_range(c.chart, {-1, 5, -1, 3}), "field viewport");
        const double x[]{0, 1, 2, 3, 4}, y[]{0, 1, 2};
        const double z[]{0, 0, missing, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2};
        tc_plot_cross_sections_data2d data{{x, 5, y, 3, z, 15}, {0, 1, nullptr, 0, nullptr, 0}};
        const tc_plot_cross_sections_style2d style{4};
        const auto group = tc_retained_chart2d_add_cross_sections(c.chart, "Profiles", true, &data, &style);
        const tc_plot_profile_style2d a{red, 1}, b{green, 1};
        require(tc_retained_chart2d_profile_set_style(c.chart, group, 0, nullptr, &a) &&
                tc_retained_chart2d_profile_set_style(c.chart, group, 1, "center", &b), "section appearance");
        require(c.legend_rows() == 3 && tc_retained_chart2d_profile_count(c.chart, group) == 3,
                "one row per profile expected");
        c.draw();
        require(c.at(.5, 0) && !c.at(2, 0) && c.at(3.5, 0) && c.at(2, 1, 1), "profile missing-value break");
        const auto hit = c.hit(group, 2, 1);
        require(hit.part == 1 && hit.index == 2 && hit.coordinate == 1 && hit.y == 1, "wrong nearest section");
        const std::uint32_t keep = 1;
        data.selection.indices = &keep;
        data.selection.index_count = 1;
        require(tc_retained_chart2d_cross_sections_set_data(c.chart, group, &data), "section replacement");
        char name[16]{};
        require(c.legend_rows() == 1 && tc_retained_chart2d_profile_name_copy(c.chart, group, 0, nullptr, 0) == 7 &&
                tc_retained_chart2d_profile_name_copy(c.chart, group, 0, name, 16) == 7 &&
                std::string_view{name} == "center", "profile legend left stale rows");
        double positions[5], values[5], coordinate{};
        require(tc_retained_chart2d_profile_copy(c.chart, group, 0, &coordinate, positions, values, 5) == 5 &&
                coordinate == 1 && positions[3] == 3 && values[3] == 1, "profile copy");
        c.draw();
        require(!c.at(.5, 0) && c.at(2, 1, 1), "stale section still visible");
        const double isolated[]{0, 0, 0, 0, 0, missing, missing, 1, missing, missing, 2, 2, 2, 2, 2};
        data.grid.z = isolated;
        require(tc_retained_chart2d_cross_sections_set_data(c.chart, group, &data), "isolated section sample");
        c.draw();
        require(!c.at(1, 1, 1) && c.at(2, 1, 1) && !c.at(3, 1, 1) && c.hit(group, 2, 1).index == 2,
                "isolated sample did not form a single visible point");
        c.remove(group);
        require(!c.legend_rows(), "removed profile legend leak");

        const double peaks[]{0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0};
        const double level = .5;
        tc_plot_contour_data2d field{{x, 5, y, 3, peaks, 15}, {&level, 1}, 0};
        tc_plot_contour_style2d lines{red, 4, TC_PLOT_COLORMAP_SOLID_2D, 0, 3};
        const auto contour = tc_retained_chart2d_add_contour(c.chart, "Two peaks", false, &field, &lines);
        double value{};
        require(tc_retained_chart2d_contour_levels(c.chart, contour, &value, 1) == 1 && value == .5, "contour levels");
        c.draw();
        require(c.at(.75, .75) && c.at(1.25, 1.25) && c.at(2.75, .75) && c.at(3.25, 1.25) && !c.at(2, 1),
                "disconnected isolines were lost or bridged");
        const auto curves = c.pixels;
        lines.labels = 1;
        require(tc_retained_chart2d_contour_set_style(c.chart, contour, &lines), "labels");
        c.draw();
        require(curves != c.pixels, "contour labels missing");
        lines.labels = 0;
        require(tc_retained_chart2d_contour_set_style(c.chart, contour, &lines), "hide labels");
        const double masked[]{0, 0, 0, 0, 0, 0, missing, 0, 1, 0, 0, 0, 0, 0, 0};
        field.grid.z = masked;
        require(tc_retained_chart2d_contour_set_data(c.chart, contour, &field), "masked field update");
        c.draw();
        require(!c.at(.75, .75) && c.at(2.75, .75), "contour traversed missing samples");

        const double plane[]{0, 1, 2, 3, 4, 0, 1, 2, 3, 4, 0, 1, 2, 3, 4};
        auto heat_style = tc_plot_heatmap_item2d_default_style();
        heat_style.colormap = TC_PLOT_COLORMAP_GRAYSCALE_2D;
        const auto heat = tc_retained_chart2d_add_named_heatmap(c.chart, "Map", false, plane, 15, 3, 5,
                                                                {-.5, 4.5, -.5, 2.5}, heat_style);
        const double slice = 2;
        field.grid.z = plane;
        field.levels = {&slice, 1};
        require(tc_retained_chart2d_contour_set_data(c.chart, contour, &field), "heatmap overlay");
        c.draw();
        require(c.at(2, .75) && c.at(2, 1.5) && !c.at(1.5, 1.5) && !c.at(2.5, 1.5), "cell-center contour alignment");
        const auto nearest = c.hit(contour, 2, .75);
        require(nearest.x == 2 && std::abs(nearest.y - .75) < 1e-5 && nearest.coordinate == 2,
                "contour hit snapped to a cell edge");
        c.remove(contour);
        c.remove(heat);
    }

    void polar_pixels(GpuHost& host) {
        Chart c(host);
        const tc_plot_polar_axes2d axes{-60, 0, 0, 0, 1, 12, 4};
        require(tc_retained_chart2d_set_polar_axes(c.chart, &axes), "preconfigured polar axes");
        const double angle[]{0, 90, 180, 270}, radius[]{-15, -15, -15, -15};
        const tc_plot_polar_data2d data{{angle, radius, 4}, 1};
        tc_plot_polar_style2d style{red, green, 4, 8, 0};
        const auto curve = tc_retained_chart2d_add_polar(c.chart, "Gain", false, &data, &style);
        require(c.snapshot(curve).kind == TC_CHART_SERIES_POLAR_2D, "polar kind");
        const auto other = tc_retained_chart2d_add_stem(c.chart, "Mixed", false, &data.samples, nullptr);
        require(!other.chart_id, "Cartesian series allowed in polar chart");
        tc_plot_polar_axes2d scale{};
        require(tc_retained_chart2d_get_polar_axes(c.chart, &scale) &&
                scale.radial_min == -60 && scale.radial_max == 0, "polar range was lost on insert");
        for (const auto& viewport : {tc_plot_rect2d{0, 0, 800, 400}, tc_plot_rect2d{0, 0, 400, 800}}) {
            c.width = static_cast<int>(viewport.width);
            c.height = static_cast<int>(viewport.height);
            const float dpi = c.width == 800 ? 1 : 1.5f;
            require(tc_retained_chart2d_set_viewport(c.chart, viewport, dpi), "polar resize");
            const auto area = c.frame().plot_area();
            const auto cx = area.x() + area.width() / 2, cy = area.y() + area.height() / 2;
            const float r = .75f * (std::min(area.width(), area.height()) / 2 - 2.25f * 12 * dpi);
            style.closed = 0;
            require(tc_retained_chart2d_polar_set_style(c.chart, curve, &style), "open polar arc");
            c.draw();
            for (const auto& p : {PlotPixelPoint2D{cx + r, cy}, {cx - r, cy}, {cx, cy + r}, {cx, cy - r}})
                require(c.colored(p, 1), "polar radii differ across axes");
            const PlotPixelPoint2D seam{cx + r / 2, cy + r / 2};
            require(!c.colored(seam), "open polar arc has a seam");
            style.closed = 1;
            require(tc_retained_chart2d_polar_set_style(c.chart, curve, &style), "close polar arc");
            c.draw();
            require(c.colored(seam), "polar arc does not close");
            require(tc_retained_chart2d_wheel(c.chart, cx, cy, 1, false), "polar zoom");
            tc_plot_scientific_hit2d hit{};
            require(tc_retained_chart2d_scientific_nearest(c.chart, curve, cx, cy - r / .9f, 1, &hit) &&
                    hit.index == 1 && hit.x == 90 && hit.y == -15, "polar hit after zoom");
            require(tc_retained_chart2d_set_polar_axes(c.chart, &axes), "polar reset");
        }
        const double zero = 0;
        const tc_plot_polar_data2d rim{{&zero, &zero, 1}, 1};
        style.width_px = 0;
        style.marker_px = 40;
        require(tc_retained_chart2d_polar_set_data(c.chart, curve, &rim) &&
                tc_retained_chart2d_polar_set_style(c.chart, curve, &style), "polar rim marker");
        const auto frame = c.frame();
        const auto area = frame.plot_area();
        const auto cx = area.x() + area.width() / 2, cy = area.y() + area.height() / 2;
        const float r = std::min(area.width(), area.height()) / 2 - 2.25f * 12 * frame.pixel_scale();
        c.draw();
        tc_plot_scientific_hit2d hit{};
        require(c.colored({cx + r - 6, cy}, 1) && !c.colored({cx + r + 8, cy}, 1) &&
                !tc_retained_chart2d_scientific_nearest(c.chart, curve, cx + r + 8, cy, 20, &hit),
                "polar marker or picking leaked outside the circle");
        c.remove(curve);
        require(c.frame().range().y_min() == -3 && c.frame().range().x_max() == 6, "Cartesian view not restored");
        const auto regular = tc_retained_chart2d_add_stem(c.chart, "Regular", true, &data.samples, nullptr);
        require(regular.chart_id && !tc_retained_chart2d_add_polar(c.chart, "", false, &data, &style).chart_id,
                "polar series allowed in Cartesian chart");
        c.remove(regular);
    }

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            series_data();
            return 0;
        }
        const std::string_view flag = argv[1];
        require(argc == 2 && (flag == "--vulkan" || flag == "--d3d11"), "expected --vulkan or --d3d11");
        const auto backend = flag == "--vulkan" ? tgfx::BackendType::Vulkan : tgfx::BackendType::D3D11;
        if (!tgfx::backend_is_compiled(backend))
            return 77;
        termin::tgfx2_set_shader_dev_compile_enabled(true);
        GpuHost host(TCPLOT_TEST_FONT, backend);
        discrete_pixels(host);
        field_pixels(host);
        polar_pixels(host);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "scientific chart test failed: %s\n", e.what());
        return 1;
    }
}

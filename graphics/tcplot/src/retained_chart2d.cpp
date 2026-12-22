#include "retained_chart2d_internal.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <exception>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <tcbase/tc_log.hpp>
#include <termin_visual_scene/scene2d.hpp>
#include <termin_visual_scene/tc_visual_scene_item2d.h>
#include <tgfx2/font_atlas.hpp>

#include "tcplot/gpu_host.hpp"
#include "tcplot/plot_grid_item2d.hpp"
#include "tcplot/plot_heatmap_item2d.hpp"
#include "tcplot/plot_series_item2d.hpp"

namespace {

    constexpr const char* kGroupType = "termin.visual.Group2D";
    constexpr const char* kRectType = "termin.visual.Rect2D";
    constexpr const char* kPathType = "termin.visual.Path2D";
    constexpr const char* kTextType = "termin.visual.Text2D";
    constexpr const char* kGridType = "tcplot.PlotGridItem2D";
    constexpr const char* kLineType = "tcplot.PlotLineSeriesItem2D";
    constexpr const char* kScatterType = "tcplot.PlotScatterSeriesItem2D";
    constexpr const char* kHeatmapType = "tcplot.PlotHeatmapItem2D";

    std::atomic<uint64_t> next_chart_id{1};

    bool same(tc_graphic_item_handle a, tc_graphic_item_handle b) {
        return a.scene_id == b.scene_id && a.index == b.index && a.generation == b.generation;
    }

    bool finite_color(tc_visual_color4f color) {
        return std::isfinite(color.r) && std::isfinite(color.g) && std::isfinite(color.b) && std::isfinite(color.a);
    }

    bool valid_rect(tc_plot_rect2d rect) {
        return std::isfinite(rect.x) && std::isfinite(rect.y) && std::isfinite(rect.width) && rect.width > 0.0f &&
               std::isfinite(rect.height) && rect.height > 0.0f;
    }

    bool valid_range(tc_plot_range2d range) {
        return std::isfinite(range.x_min) && std::isfinite(range.x_max) && std::isfinite(range.y_min) &&
               std::isfinite(range.y_max) && range.x_max > range.x_min && range.y_max > range.y_min;
    }

    bool valid_axis_range(double minimum, double maximum) {
        return std::isfinite(minimum) && std::isfinite(maximum) && maximum > minimum;
    }

    bool valid_theme(const tc_chart2d_theme& theme) {
        return finite_color(theme.background_color) && finite_color(theme.plot_background_color) &&
               finite_color(theme.foreground_color) && finite_color(theme.axis_color) &&
               std::isfinite(theme.grid_style.r) && std::isfinite(theme.grid_style.g) &&
               std::isfinite(theme.grid_style.b) && std::isfinite(theme.grid_style.a) &&
               std::isfinite(theme.grid_style.width_px) && theme.grid_style.width_px > 0.0f &&
               std::isfinite(theme.axis_width_logical_px) && theme.axis_width_logical_px > 0.0f &&
               std::isfinite(theme.font_size_logical_px) && theme.font_size_logical_px > 0.0f &&
               std::isfinite(theme.title_font_size_logical_px) && theme.title_font_size_logical_px > 0.0f &&
               std::isfinite(theme.tick_length_logical_px) && theme.tick_length_logical_px >= 0.0f &&
               std::isfinite(theme.gap_logical_px) && theme.gap_logical_px >= 0.0f &&
               std::isfinite(theme.outer_padding_logical_px) && theme.outer_padding_logical_px >= 0.0f &&
               std::isfinite(theme.x_tick_spacing_logical_px) && theme.x_tick_spacing_logical_px > 0.0f &&
               std::isfinite(theme.y_tick_spacing_logical_px) && theme.y_tick_spacing_logical_px > 0.0f;
    }

    tc_visual_fill_paint2d fill(tc_visual_color4f color) {
        return {color, TC_VISUAL_FILL_RULE_NON_ZERO};
    }

    tc_visual_stroke_paint2d stroke(tc_visual_color4f color, float width) {
        return {color, width, TC_VISUAL_STROKE_JOIN_MITER, TC_VISUAL_STROKE_CAP_SQUARE, 4.0f, nullptr, 0, 0.0f};
    }

    tc_rect2f visual_rect(tc_plot_rect2d rect) {
        return {rect.x, rect.y, rect.width, rect.height};
    }

    tc_bounds2f visual_bounds(tc_plot_rect2d rect) {
        return {rect.x, rect.y, rect.x + rect.width, rect.y + rect.height};
    }

    tc_visual_path2d_view path_view(const std::vector<tc_visual_path_verb2d>& verbs,
                                    const std::vector<tc_vec2f>& points) {
        return {verbs.data(), verbs.size(), points.data(), points.size()};
    }

    void append_path_line(std::vector<tc_visual_path_verb2d>& verbs,
                          std::vector<tc_vec2f>& points,
                          float x0,
                          float y0,
                          float x1,
                          float y1) {
        verbs.push_back(TC_VISUAL_PATH_MOVE_TO);
        verbs.push_back(TC_VISUAL_PATH_LINE_TO);
        points.push_back({x0, y0});
        points.push_back({x1, y1});
    }

} // namespace

namespace tcplot {
    namespace detail {

        RetainedChart2D::RetainedChart2D(tcplot::GpuHost& host,
                                         tc_visual_scene_handle scene,
                                         bool owns_scene,
                                         tc_plot_rect2d viewport,
                                         tc_plot_range2d range,
                                         std::string font_uri,
                                         float pixel_scale,
                                         tc_chart2d_theme theme)
            : host_(&host),
              scene_(scene),
              owns_scene_(owns_scene),
              viewport_(viewport),
              range_(range),
              font_uri_(std::move(font_uri)),
              pixel_scale_(pixel_scale),
              theme_(theme),
              chart_id_(next_chart_id.fetch_add(1)) {
            if (!tc_visual_scene_is_valid(scene_))
                throw std::invalid_argument("RetainedChart2D requires a live scene");
            if (!valid_rect(viewport_) || !valid_range(range_) || !std::isfinite(pixel_scale_) ||
                pixel_scale_ <= 0.0f || font_uri_.empty() || !valid_theme(theme_)) {
                throw std::invalid_argument("RetainedChart2D configuration is invalid");
            }
            try {
                create_tree();
                apply_layout();
            } catch (...) {
                cleanup();
                throw;
            }
        }

        RetainedChart2D::~RetainedChart2D() {
            cleanup();
        }

        tc_visual_scene_handle RetainedChart2D::scene() const {
            return scene_;
        }

        tc_plot_projection_handle2d RetainedChart2D::projection() const {
            return projection_;
        }

        tc_plot_range2d RetainedChart2D::range() const {
            return range_;
        }

        std::pair<double, double> RetainedChart2D::y_axis_range(tc_chart_y_axis2d axis) const {
            if (axis == TC_CHART_Y_AXIS_LEFT_2D)
                return {range_.y_min, range_.y_max};
            if (axis == TC_CHART_Y_AXIS_RIGHT_2D)
                return {right_y_min_, right_y_max_};
            throw std::invalid_argument("chart Y axis is invalid");
        }

        tc_chart2d_theme RetainedChart2D::theme() const {
            return theme_;
        }

        tc_chart2d_layout RetainedChart2D::layout() const {
            return {viewport_, plot_area_, pixel_scale_, layout_revision_};
        }

        tc_graphic_item_handle RetainedChart2D::part(tc_chart2d_part value) const {
            switch (value) {
            case TC_CHART2D_PART_ROOT:
                return root_;
            case TC_CHART2D_PART_BACKGROUND:
                return background_;
            case TC_CHART2D_PART_PLOT_AREA:
                return plot_area_root_;
            case TC_CHART2D_PART_PLOT_BACKGROUND:
                return plot_background_;
            case TC_CHART2D_PART_GRID:
                return grid_;
            case TC_CHART2D_PART_SERIES_ROOT:
                return series_root_;
            case TC_CHART2D_PART_ANNOTATIONS_ROOT:
                return annotations_root_;
            case TC_CHART2D_PART_CHROME_ROOT:
                return chrome_root_;
            case TC_CHART2D_PART_X_AXIS_ROOT:
                return x_axis_root_;
            case TC_CHART2D_PART_Y_AXIS_ROOT:
                return left_y_axis_.root;
            case TC_CHART2D_PART_X_AXIS:
                return x_axis_;
            case TC_CHART2D_PART_Y_AXIS:
                return left_y_axis_.path;
            case TC_CHART2D_PART_X_TICK_LABELS_ROOT:
                return x_tick_labels_root_;
            case TC_CHART2D_PART_Y_TICK_LABELS_ROOT:
                return left_y_axis_.tick_root;
            case TC_CHART2D_PART_TITLE:
                return title_item_;
            case TC_CHART2D_PART_X_AXIS_LABEL:
                return x_axis_label_item_;
            case TC_CHART2D_PART_Y_AXIS_LABEL:
                return left_y_axis_.label;
            case TC_CHART2D_PART_LEGEND_ROOT:
                return legend_root_;
            case TC_CHART2D_PART_OVERLAY_ROOT:
                return overlay_root_;
            case TC_CHART2D_PART_RIGHT_Y_AXIS_ROOT:
                return right_y_axis_.root;
            case TC_CHART2D_PART_RIGHT_Y_AXIS:
                return right_y_axis_.path;
            case TC_CHART2D_PART_RIGHT_Y_TICK_LABELS_ROOT:
                return right_y_axis_.tick_root;
            case TC_CHART2D_PART_RIGHT_Y_AXIS_LABEL:
                return right_y_axis_.label;
            }
            return tc_graphic_item_handle_invalid();
        }

        void RetainedChart2D::set_viewport(tc_plot_rect2d viewport, float pixel_scale) {
            if (!valid_rect(viewport) || !std::isfinite(pixel_scale) || pixel_scale <= 0.0f)
                throw std::invalid_argument("chart viewport is invalid");
            viewport_ = viewport;
            pixel_scale_ = pixel_scale;
            apply_layout();
        }

        void RetainedChart2D::set_range(tc_plot_range2d range) {
            if (!valid_range(range))
                throw std::invalid_argument("chart range is invalid");
            range_ = range;
            apply_layout();
        }

        void RetainedChart2D::set_y_axis_range(tc_chart_y_axis2d axis, double minimum, double maximum) {
            const auto [old_min, old_max] = y_axis_range(axis);
            tc_plot_range2d next{range_.x_min, range_.x_max, minimum, maximum};
            if (!valid_axis_range(minimum, maximum))
                throw std::invalid_argument("chart Y range is invalid");
            if (axis == TC_CHART_Y_AXIS_LEFT_2D) {
                set_range(next);
                return;
            }
            if (has_right_axis() && old_min == minimum && old_max == maximum)
                return;
            right_y_min_ = minimum;
            right_y_max_ = maximum;
            if (has_right_axis()) {
                update_right_y_axis();
                ++layout_revision_;
            } else {
                enable_right_axis();
            }
        }

        void RetainedChart2D::set_x_range(double x_min, double x_max) {
            if (!std::isfinite(x_min) || !std::isfinite(x_max) || x_max <= x_min)
                throw std::invalid_argument("chart X range is invalid");
            if (range_.x_min == x_min && range_.x_max == x_max)
                return;
            range_.x_min = x_min;
            range_.x_max = x_max;
            if (cartesian_range_)
                apply_layout();
            else
                apply_x_range();
        }

        void RetainedChart2D::set_frame(tc_plot_rect2d viewport, float pixel_scale, tc_plot_range2d range) {
            if (!valid_rect(viewport) || !std::isfinite(pixel_scale) || pixel_scale <= 0.0f || !valid_range(range))
                throw std::invalid_argument("chart frame is invalid");
            viewport_ = viewport;
            pixel_scale_ = pixel_scale;
            range_ = range;
            apply_layout();
        }

        void RetainedChart2D::fit(double padding_fraction, bool fit_x, bool fit_y) {
            if (!std::isfinite(padding_fraction) || padding_fraction < 0.0)
                throw std::invalid_argument("chart fit padding is invalid");
            const auto [left, right] = series_bounds();
            if (cartesian_range_) {
                if (fit_y)
                    set_range(c_range(tcplot::PolarScale2D::fit(left, padding_fraction)));
                return;
            }
            auto shared = left;
            extend_bounds(shared, right);
            const auto fitted_x = tcplot::fit_optional_plot_range2d(shared, padding_fraction);
            if (!fitted_x)
                throw std::runtime_error("failed to fit chart series bounds");
            if (!fit_y) {
                set_x_range(fitted_x->x_min(), fitted_x->x_max());
                return;
            }
            const auto fitted_left = tcplot::fit_optional_plot_range2d(left, padding_fraction);
            const auto fitted_right = right ? tcplot::fit_plot_range2d(*right, padding_fraction) : std::nullopt;
            const tc_plot_range2d next = {
                fit_x ? fitted_x->x_min() : range_.x_min,
                fit_x ? fitted_x->x_max() : range_.x_max,
                fitted_left && (left || !has_right_axis()) ? fitted_left->y_min() : range_.y_min,
                fitted_left && (left || !has_right_axis()) ? fitted_left->y_max() : range_.y_max,
            };
            if (!fitted_left || !valid_range(next) ||
                (right && (!fitted_right || !valid_axis_range(fitted_right->y_min(), fitted_right->y_max()))))
                throw std::runtime_error("failed to fit chart Y bounds");
            if (fitted_right) {
                right_y_min_ = fitted_right->y_min();
                right_y_max_ = fitted_right->y_max();
            }
            set_range(next);
        }

        bool RetainedChart2D::pointer_down(float x, float y, int button) {
            if (cartesian_range_)
                return false;
            const bool consumed = interaction_.pointer_down(frame(), x, y, button);
            if (consumed && has_right_axis())
                right_interaction_.pointer_down(frame(TC_CHART_Y_AXIS_RIGHT_2D), x, y, button);
            return consumed;
        }

        bool RetainedChart2D::pointer_move(float x, float y) {
            const auto next = interaction_.pointer_move(x, y);
            if (!next)
                return false;
            apply_navigation(*next, right_interaction_.pointer_move(x, y));
            return true;
        }

        bool RetainedChart2D::pointer_up(int button) {
            right_interaction_.pointer_up(button);
            return interaction_.pointer_up(button);
        }

        bool RetainedChart2D::wheel(float x, float y, float steps, bool x_only) {
            if (cartesian_range_) {
                const auto next = scale_->zoom(frame(), x, y, steps);
                if (!next)
                    return false;
                set_range(c_range(*next));
                return true;
            }
            const auto next = interaction_.wheel(frame(), x, y, steps, x_only);
            if (!next)
                return false;
            if (x_only) {
                set_x_range(next->x_min(), next->x_max());
            } else {
                const auto right = has_right_axis()
                                       ? right_interaction_.wheel(frame(TC_CHART_Y_AXIS_RIGHT_2D), x, y, steps, false)
                                       : std::nullopt;
                apply_navigation(*next, right);
            }
            return true;
        }

        void RetainedChart2D::cancel_interaction() {
            interaction_.cancel();
            right_interaction_.cancel();
        }

        void RetainedChart2D::set_theme(tc_chart2d_theme theme) {
            if (!valid_theme(theme))
                throw std::invalid_argument("chart theme is invalid");
            theme_ = theme;
            apply_layout();
        }

        void RetainedChart2D::set_title(std::string value) {
            title_ = std::move(value);
            apply_layout();
        }

        void RetainedChart2D::set_x_label(std::string value) {
            x_label_ = std::move(value);
            apply_layout();
        }

        void RetainedChart2D::set_y_label(std::string value) {
            y_label_ = std::move(value);
            apply_layout();
        }

        void RetainedChart2D::set_right_y_label(std::string value) {
            right_y_label_ = std::move(value);
            if (has_right_axis())
                apply_layout();
            else
                enable_right_axis();
        }

        bool RetainedChart2D::replace_part(tc_chart2d_part part_id, tc_graphic_item_handle replacement) {
            PartSlot slot = replaceable_part(part_id);
            if (!slot.handle || !slot.parent || slot.type == nullptr ||
                tc_graphic_item_handle_is_invalid(replacement) ||
                !tc_visual_scene_item_is_type(scene_, replacement, slot.type))
                return false;
            if (same(*slot.handle, replacement))
                return true;
            const size_t index = tc_visual_scene_item_child_count(scene_, *slot.parent);
            if (!tc_visual_scene_item_set_parent(scene_, replacement, *slot.parent, index) ||
                !tc_visual_scene_item_set_z_order(scene_, replacement, slot.z_order))
                return false;
            const tc_graphic_item_handle previous = *slot.handle;
            *slot.handle = replacement;
            if (!tc_graphic_item_handle_is_invalid(previous))
                tc_visual_scene_destroy_item(scene_, previous);
            apply_layout();
            return true;
        }

        bool RetainedChart2D::remove_part(tc_chart2d_part part_id) {
            PartSlot slot = replaceable_part(part_id);
            if (!slot.handle || tc_graphic_item_handle_is_invalid(*slot.handle))
                return false;
            const tc_graphic_item_handle previous = *slot.handle;
            *slot.handle = tc_graphic_item_handle_invalid();
            return tc_visual_scene_destroy_item(scene_, previous);
        }

        tc_graphic_item_handle RetainedChart2D::add_line(
            const double* x, const double* y, const double* scalar, size_t count, tc_plot_line_style_state2d style) {
            const tc_chart_series_handle2d series = add_named_line("", false, x, y, scalar, count, style);
            const SeriesSlot* slot = resolve_series(series);
            return slot ? slot->item : tc_graphic_item_handle_invalid();
        }

        tc_graphic_item_handle RetainedChart2D::add_scatter(const double* x,
                                                            const double* y,
                                                            size_t count,
                                                            tc_plot_scatter_style_state2d style) {
            const tc_chart_series_handle2d series = add_named_scatter("", false, x, y, count, style);
            const SeriesSlot* slot = resolve_series(series);
            return slot ? slot->item : tc_graphic_item_handle_invalid();
        }

        bool RetainedChart2D::remove_series(tc_graphic_item_handle item) {
            for (SeriesSlot& slot : series_) {
                if (slot.alive && same(slot.item, item))
                    return remove_semantic_series(series_handle(slot));
            }
            if ((!tc_visual_scene_item_is_type(scene_, item, kLineType) &&
                 !tc_visual_scene_item_is_type(scene_, item, kScatterType)) ||
                !same(tc_visual_scene_item_parent(scene_, item), series_root_))
                return false;
            return tc_visual_scene_destroy_item(scene_, item);
        }

        tc_chart_series_handle2d RetainedChart2D::add_named_line(std::string name,
                                                                 bool show_in_legend,
                                                                 const double* x,
                                                                 const double* y,
                                                                 const double* scalar,
                                                                 size_t count,
                                                                 tc_plot_line_style_state2d style,
                                                                 tc_chart_y_axis2d axis) {
            require_cartesian();
            y_axis_range(axis);
            tc_graphic_item_handle item =
                adopt_series(tc_plot_line_series_item2d_create(scene_, projection_, x, y, scalar, count, style));
            if (tc_graphic_item_handle_is_invalid(item))
                throw std::runtime_error("failed to create chart line series");
            SeriesSlot* allocated = nullptr;
            try {
                SeriesSlot& slot = allocate_series(TC_CHART_SERIES_LINE_2D);
                allocated = &slot;
                slot.item = item;
                slot.name = std::move(name);
                slot.show_in_legend = show_in_legend;
                slot.axis = axis;
                if (axis == TC_CHART_Y_AXIS_RIGHT_2D) {
                    enable_right_axis();
                    if (!tc_plot_line_series_item2d_set_projection(scene_, item, right_projection_))
                        throw std::runtime_error("failed to assign chart line series to right axis");
                }
                update_legend();
                return series_handle(slot);
            } catch (...) {
                if (allocated)
                    rollback_series_allocation(*allocated);
                tc_visual_scene_destroy_item(scene_, item);
                throw;
            }
        }

        tc_chart_series_handle2d RetainedChart2D::add_named_scatter(std::string name,
                                                                    bool show_in_legend,
                                                                    const double* x,
                                                                    const double* y,
                                                                    size_t count,
                                                                    tc_plot_scatter_style_state2d style) {
            require_cartesian();
            tc_graphic_item_handle item =
                adopt_series(tc_plot_scatter_series_item2d_create(scene_, projection_, x, y, count, style));
            if (tc_graphic_item_handle_is_invalid(item))
                throw std::runtime_error("failed to create chart scatter series");
            SeriesSlot* allocated = nullptr;
            try {
                SeriesSlot& slot = allocate_series(TC_CHART_SERIES_SCATTER_2D);
                allocated = &slot;
                slot.item = item;
                slot.name = std::move(name);
                slot.show_in_legend = show_in_legend;
                update_legend();
                return series_handle(slot);
            } catch (...) {
                if (allocated)
                    rollback_series_allocation(*allocated);
                tc_visual_scene_destroy_item(scene_, item);
                throw;
            }
        }

        bool RetainedChart2D::series_valid(tc_chart_series_handle2d series) const {
            return resolve_series(series) != nullptr;
        }

        tc_chart_series_handle2d RetainedChart2D::add_named_heatmap(std::string name,
                                                                    bool show_in_legend,
                                                                    const double* values,
                                                                    size_t count,
                                                                    uint32_t rows,
                                                                    uint32_t columns,
                                                                    tc_plot_range2d bounds,
                                                                    tc_plot_heatmap_style2d style) {
            require_cartesian();
            const auto item =
                tc_plot_heatmap_item2d_create(scene_, projection_, values, count, rows, columns, bounds, style);
            require(item, "failed to create chart heatmap series");
            SeriesSlot* allocated = nullptr;
            try {
                // A field is below the grid and all line/scatter overlays, regardless
                // of creation order. It still shares plot-area clipping/projection.
                set_parent(item, plot_area_root_);
                if (!tc_visual_scene_item_set_z_order(scene_, item, 5))
                    throw std::runtime_error("failed to set heatmap layer order");
                SeriesSlot& slot = allocate_series(TC_CHART_SERIES_HEATMAP_2D);
                allocated = &slot;
                slot.item = item;
                slot.name = std::move(name);
                slot.show_in_legend = show_in_legend;
                update_legend();
                return series_handle(slot);
            } catch (...) {
                if (allocated)
                    rollback_series_allocation(*allocated);
                tc_visual_scene_destroy_item(scene_, item);
                throw;
            }
        }

        tc_chart_series_handle2d RetainedChart2D::add_scientific(std::string name,
                                                                 bool legend,
                                                                 const tcplot::ScientificData2D& data,
                                                                 const tcplot::ScientificStyle2D& style) {
            const bool polar = std::holds_alternative<tc_plot_polar_data2d>(data);
            const bool first_polar = polar && !cartesian_range_;
            if (first_polar && has_series())
                throw std::invalid_argument("remove Cartesian series before adding a polar curve");
            if (!polar)
                require_cartesian();
            termin::visual::TcVisualScene scene{scene_};
            auto body = std::make_unique<tcplot::ScientificSeriesItem2D>(
                tcplot::PlotProjection2D{projection_}, data, style, scale_);
            const auto kind = body->kind();
            std::optional<tcplot::PlotRange2D> polar_range;
            if (first_polar)
                polar_range = configured_polar_ ? *configured_polar_ : tcplot::PolarScale2D::fit(body->data_bounds());
            const auto adopted = scene.adopt(std::move(body));
            if (!adopted)
                throw std::runtime_error("failed to create scientific series");
            const auto item = adopt_series(*adopted);
            require(item, "failed to attach scientific series");
            SeriesSlot* allocated = nullptr;
            try {
                auto& slot = allocate_series(kind);
                allocated = &slot;
                slot.item = item;
                slot.name = std::move(name);
                slot.show_in_legend = legend;
                if (first_polar) {
                    cancel_interaction();
                    cartesian_range_ = range_;
                    set_range(c_range(*polar_range));
                } else {
                    update_legend();
                }
                return series_handle(slot);
            } catch (...) {
                if (allocated)
                    rollback_series_allocation(*allocated);
                tc_visual_scene_destroy_item(scene_, item);
                if (first_polar && cartesian_range_)
                    restore_cartesian();
                throw;
            }
        }

        const tcplot::ScientificSeriesItem2D& RetainedChart2D::scientific(tc_chart_series_handle2d series) const {
            const auto* slot = resolve_series(series);
            termin::visual::TcVisualScene scene{scene_};
            const auto* item = slot ? tcplot::resolve_scientific_series2d(scene, slot->item) : nullptr;
            if (!item)
                throw std::invalid_argument("stale, foreign or non-scientific series handle");
            return *item;
        }

        std::optional<tc_plot_scientific_hit2d>
        RetainedChart2D::scientific_nearest(tc_chart_series_handle2d series, float x, float y, float tolerance) const {
            const auto& plot = scientific(series);
            termin::visual::TcVisualScene scene{scene_};
            const auto* item = scene.resolve(plot.handle());
            if (!item || !scene.effective_visible(*item))
                return std::nullopt;
            return plot.nearest(x, y, tolerance);
        }

        void RetainedChart2D::set_polar_axes(const tc_plot_polar_axes2d& axes) {
            if (!cartesian_range_ && has_series())
                throw std::invalid_argument("polar axes cannot be applied to Cartesian data");
            scale_->configure(axes);
            configured_polar_ = tcplot::PlotRange2D{0, 2 * std::numbers::pi, axes.radial_min, axes.radial_max};
            if (cartesian_range_)
                set_range(c_range(*configured_polar_));
        }

        tc_plot_polar_axes2d RetainedChart2D::polar_axes() const {
            return scale_->snapshot(cartesian_range_ ? frame().range()
                                                     : configured_polar_.value_or(tcplot::PlotRange2D{}));
        }

        bool RetainedChart2D::set_heatmap_series_style(tc_chart_series_handle2d series, tc_plot_heatmap_style2d style) {
            SeriesSlot* slot = resolve_series(series);
            if (!slot || slot->kind != TC_CHART_SERIES_HEATMAP_2D ||
                !tc_plot_heatmap_item2d_set_style(scene_, slot->item, style))
                return false;
            update_legend();
            return true;
        }

        bool RetainedChart2D::series_snapshot(tc_chart_series_handle2d series,
                                              tc_chart_series_snapshot2d& snapshot) const {
            const SeriesSlot* slot = resolve_series(series);
            if (!slot)
                return false;
            const auto bounds = series_item_bounds(slot->item);
            bool visible = false;
            if (!tc_visual_scene_item_get_visible(scene_, slot->item, &visible))
                return false;
            snapshot = {
                slot->kind,
                slot->item,
                visible,
                slot->show_in_legend,
                bounds.has_value(),
                bounds ? c_range(*bounds) : tc_plot_range2d{},
            };
            return true;
        }

        const std::string* RetainedChart2D::series_name(tc_chart_series_handle2d series) const {
            const SeriesSlot* slot = resolve_series(series);
            return slot ? &slot->name : nullptr;
        }

        bool RetainedChart2D::set_series_name(tc_chart_series_handle2d series, std::string name) {
            SeriesSlot* slot = resolve_series(series);
            if (!slot)
                return false;
            slot->name = std::move(name);
            update_legend();
            return true;
        }

        bool RetainedChart2D::set_series_visible(tc_chart_series_handle2d series, bool visible) {
            SeriesSlot* slot = resolve_series(series);
            if (!slot || !tc_visual_scene_item_set_visible(scene_, slot->item, visible))
                return false;
            update_legend();
            return true;
        }

        bool RetainedChart2D::set_series_legend_visible(tc_chart_series_handle2d series, bool show) {
            SeriesSlot* slot = resolve_series(series);
            if (!slot)
                return false;
            slot->show_in_legend = show;
            update_legend();
            return true;
        }

        bool RetainedChart2D::set_line_series_style(tc_chart_series_handle2d series, tc_plot_line_style_state2d style) {
            SeriesSlot* slot = resolve_series(series);
            if (!slot || slot->kind != TC_CHART_SERIES_LINE_2D ||
                !tc_plot_line_series_item2d_set_style(scene_, slot->item, style))
                return false;
            update_legend();
            return true;
        }

        bool RetainedChart2D::set_scatter_series_style(tc_chart_series_handle2d series,
                                                       tc_plot_scatter_style_state2d style) {
            SeriesSlot* slot = resolve_series(series);
            if (!slot || slot->kind != TC_CHART_SERIES_SCATTER_2D ||
                !tc_plot_scatter_series_item2d_set_style(scene_, slot->item, style))
                return false;
            update_legend();
            return true;
        }

        bool RetainedChart2D::remove_semantic_series(tc_chart_series_handle2d series) {
            SeriesSlot* slot = resolve_series_slot(series);
            if (!slot)
                return false;
            const uint32_t index = slot->index;
            clear_legend(*slot);
            if (!tc_graphic_item_handle_is_invalid(slot->item))
                tc_visual_scene_destroy_item(scene_, slot->item);
            slot->alive = false;
            slot->item = tc_graphic_item_handle_invalid();
            slot->name.clear();
            ++slot->generation;
            if (slot->generation == 0)
                ++slot->generation;
            free_series_.push_back(index);
            if (cartesian_range_ && !has_series())
                restore_cartesian();
            else
                update_legend();
            return true;
        }

        bool RetainedChart2D::has_series() const {
            return std::any_of(series_.begin(), series_.end(), [](const auto& slot) { return slot.alive; });
        }

        void RetainedChart2D::require_cartesian() const {
            if (cartesian_range_)
                throw std::invalid_argument("remove polar curves before adding Cartesian series");
        }

        void RetainedChart2D::restore_cartesian() {
            range_ = *cartesian_range_;
            cartesian_range_.reset();
            apply_layout();
        }

        tcplot::PlotFrame2D RetainedChart2D::frame(tc_chart_y_axis2d axis) const {
            const auto [y_min, y_max] = y_axis_range(axis);
            return {
                {viewport_.x, viewport_.y, viewport_.width, viewport_.height},
                {plot_area_.x, plot_area_.y, plot_area_.width, plot_area_.height},
                {range_.x_min, range_.x_max, y_min, y_max},
                {plot_area_.x, plot_area_.y, plot_area_.width, plot_area_.height},
                pixel_scale_,
            };
        }

        tc_plot_range2d RetainedChart2D::c_range(const tcplot::PlotRange2D& value) {
            return {value.x_min(), value.x_max(), value.y_min(), value.y_max()};
        }

        void RetainedChart2D::apply_navigation(const tcplot::PlotRange2D& left,
                                               const std::optional<tcplot::PlotRange2D>& right) {
            const tc_plot_range2d next = c_range(left);
            if (!valid_range(next) || (right && !valid_axis_range(right->y_min(), right->y_max())))
                throw std::invalid_argument("chart navigation range is invalid");
            if (right) {
                right_y_min_ = right->y_min();
                right_y_max_ = right->y_max();
            }
            set_range(next);
        }

        RetainedChart2D::SeriesSlot& RetainedChart2D::allocate_series(tc_chart_series_kind2d kind) {
            uint32_t index = 0;
            if (free_series_.empty()) {
                index = static_cast<uint32_t>(series_.size());
                series_.push_back({});
                series_.back().index = index;
            } else {
                index = free_series_.back();
                free_series_.pop_back();
            }
            SeriesSlot& slot = series_[index];
            slot.alive = true;
            slot.kind = kind;
            slot.show_in_legend = false;
            slot.axis = TC_CHART_Y_AXIS_LEFT_2D;
            return slot;
        }

        void RetainedChart2D::rollback_series_allocation(SeriesSlot& slot) {
            clear_legend(slot);
            slot.alive = false;
            slot.item = tc_graphic_item_handle_invalid();
            slot.name.clear();
            ++slot.generation;
            if (slot.generation == 0)
                ++slot.generation;
            free_series_.push_back(slot.index);
        }

        tc_chart_series_handle2d RetainedChart2D::series_handle(const SeriesSlot& slot) const {
            return {chart_id_, slot.index, slot.generation};
        }

        RetainedChart2D::SeriesSlot* RetainedChart2D::resolve_series_slot(tc_chart_series_handle2d series) {
            if (series.chart_id != chart_id_ || series.index >= series_.size())
                return nullptr;
            SeriesSlot& slot = series_[series.index];
            if (!slot.alive || slot.generation != series.generation)
                return nullptr;
            return &slot;
        }

        RetainedChart2D::SeriesSlot* RetainedChart2D::resolve_series(tc_chart_series_handle2d series) {
            SeriesSlot* slot = resolve_series_slot(series);
            if (!slot)
                return nullptr;
            const char* expected = slot->kind == TC_CHART_SERIES_LINE_2D      ? kLineType
                                   : slot->kind == TC_CHART_SERIES_SCATTER_2D ? kScatterType
                                   : slot->kind == TC_CHART_SERIES_HEATMAP_2D
                                       ? kHeatmapType
                                       : tcplot::ScientificSeriesItem2D::type_name_2d;
            return expected && tc_visual_scene_item_is_type(scene_, slot->item, expected) ? slot : nullptr;
        }

        const RetainedChart2D::SeriesSlot* RetainedChart2D::resolve_series(tc_chart_series_handle2d series) const {
            return const_cast<RetainedChart2D*>(this)->resolve_series(series);
        }

        void RetainedChart2D::require(tc_graphic_item_handle handle, const char* operation) {
            if (tc_graphic_item_handle_is_invalid(handle))
                throw std::runtime_error(operation);
        }

        void RetainedChart2D::set_parent(tc_graphic_item_handle child, tc_graphic_item_handle parent) {
            const size_t index = tc_visual_scene_item_child_count(scene_, parent);
            if (!tc_visual_scene_item_set_parent(scene_, child, parent, index))
                throw std::runtime_error("failed to adopt chart item");
        }

        tc_graphic_item_handle RetainedChart2D::create_group(tc_graphic_item_handle parent) {
            tc_graphic_item_handle result = tc_visual_group_item2d_create(scene_, parent);
            require(result, "failed to create chart group");
            return result;
        }

        tc_graphic_item_handle RetainedChart2D::create_rect(tc_graphic_item_handle parent, tc_visual_color4f color) {
            tc_graphic_item_handle result =
                tc_visual_rect_item2d_create(scene_, parent, visual_rect(viewport_), fill(color), nullptr);
            require(result, "failed to create chart rectangle");
            return result;
        }

        tc_graphic_item_handle RetainedChart2D::create_path(tc_graphic_item_handle parent) {
            const std::vector<tc_visual_path_verb2d> verbs = {TC_VISUAL_PATH_MOVE_TO, TC_VISUAL_PATH_LINE_TO};
            const std::vector<tc_vec2f> points = {{0, 0}, {1, 0}};
            tc_visual_stroke_paint2d paint = stroke(theme_.axis_color, 1.0f);
            tc_graphic_item_handle result =
                tc_visual_path_item2d_create(scene_, parent, path_view(verbs, points), nullptr, &paint);
            require(result, "failed to create chart path");
            return result;
        }

        tc_graphic_item_handle RetainedChart2D::create_text(tc_graphic_item_handle parent,
                                                            tc_visual_text_anchor2d anchor) {
            const tc_visual_text_desc2d desc = {" ",
                                                font_uri_.c_str(),
                                                {0, 0},
                                                theme_.font_size_logical_px,
                                                theme_.foreground_color,
                                                anchor,
                                                visual_bounds(viewport_)};
            tc_graphic_item_handle result = tc_visual_text_item2d_create(scene_, parent, &desc);
            require(result, "failed to create chart text");
            return result;
        }

        void RetainedChart2D::clear_legend(SeriesSlot& slot, size_t keep) {
            while (slot.legend_rows.size() > keep) {
                tc_visual_scene_destroy_item(scene_, slot.legend_rows.back().group);
                slot.legend_rows.pop_back();
            }
        }

        RetainedChart2D::LegendRow RetainedChart2D::create_legend_row() {
            const auto group = create_group(legend_root_);
            try {
                tc_visual_scene_item_set_z_order(scene_, group, 1);
                return {group, create_path(group), create_text(group, TC_VISUAL_TEXT_ANCHOR_LEFT)};
            } catch (...) {
                tc_visual_scene_destroy_item(scene_, group);
                throw;
            }
        }

        tc_visual_stroke_paint2d RetainedChart2D::legend_stroke(const SeriesSlot& slot) const {
            tc_visual_color4f color = theme_.foreground_color;
            float width = 2.0f * pixel_scale_;
            if (slot.kind == TC_CHART_SERIES_LINE_2D) {
                tc_plot_series_snapshot2d snapshot{};
                tc_plot_line_style_state2d style{};
                if (tc_plot_line_series_item2d_snapshot(scene_, slot.item, &snapshot, &style)) {
                    color = {style.color.r, style.color.g, style.color.b, style.color.a};
                    width = std::max(1.0f, style.thickness_px);
                }
            } else if (slot.kind == TC_CHART_SERIES_SCATTER_2D) {
                tc_plot_series_snapshot2d snapshot{};
                tc_plot_scatter_style_state2d style{};
                if (tc_plot_scatter_series_item2d_snapshot(scene_, slot.item, &snapshot, &style)) {
                    color = {style.color.r, style.color.g, style.color.b, style.color.a};
                    width = std::max(2.0f, style.diameter_px);
                }
            } else if (slot.kind == TC_CHART_SERIES_HEATMAP_2D) {
                termin::visual::TcVisualScene scene{scene_};
                if (const auto* heatmap = tcplot::resolve_plot_heatmap_item2d(scene, slot.item)) {
                    const auto style = heatmap->style();
                    const auto swatch =
                        tcplot::styles::colormap(static_cast<tcplot::SurfaceColorMap>(style.colormap), 0.5f);
                    color = {swatch.r, swatch.g, swatch.b, swatch.a};
                }
            }
            bool visible = true;
            tc_visual_scene_item_get_visible(scene_, slot.item, &visible);
            if (!visible)
                color.a *= 0.35f;
            return stroke(color, width);
        }

        void RetainedChart2D::update_legend() {
            if (tc_graphic_item_handle_is_invalid(legend_root_))
                return;
            const float scale = pixel_scale_;
            const float gap = theme_.gap_logical_px * scale;
            const float padding = std::max(4.0f * scale, gap);
            const float font_size = theme_.font_size_logical_px * scale;
            const auto metrics = tcplot::measure_plot_text2d(host_->font(), "Mg", theme_.font_size_logical_px, scale);
            if (!metrics)
                throw std::runtime_error("failed to measure chart legend");

            struct Row {
                LegendRow items;
                std::string name;
                tc_visual_stroke_paint2d paint;
            };
            std::vector<Row> rows;
            float widest_label = 0.0f;
            termin::visual::TcVisualScene scene{scene_};
            for (auto& slot : series_) {
                size_t used = 0;
                const auto add = [&](const std::string& name, tc_visual_stroke_paint2d paint) {
                    const auto measured =
                        tcplot::measure_plot_text2d(host_->font(), name, theme_.font_size_logical_px, scale);
                    if (!measured)
                        throw std::runtime_error("failed to measure legend label");
                    widest_label = std::max(widest_label, measured->width);
                    if (used == slot.legend_rows.size())
                        slot.legend_rows.push_back(create_legend_row());
                    rows.push_back({slot.legend_rows[used++], name, paint});
                };
                if (slot.alive && slot.show_in_legend) {
                    if (const auto* plot = tcplot::resolve_scientific_series2d(scene, slot.item)) {
                        bool shown = false;
                        if (tc_visual_scene_item_get_visible(scene_, slot.item, &shown) && shown) {
                            for (const auto& entry : plot->legend_entries(slot.name)) {
                                const auto c = entry.color;
                                add(entry.name, stroke({c.r, c.g, c.b, c.a}, 2 * scale));
                            }
                        }
                    } else if (!slot.name.empty()) {
                        add(slot.name, legend_stroke(slot));
                    }
                }
                clear_legend(slot, used);
            }
            const auto visible_count = rows.size();
            const bool visible = !rows.empty();
            if (!tc_visual_scene_item_set_visible(scene_, legend_root_, visible) ||
                !tc_visual_scene_item_set_visible(scene_, legend_background_, visible))
                throw std::runtime_error("failed to update legend visibility");
            if (!visible)
                return;

            const float swatch_width = 24.0f * scale;
            const float row_height = std::max(metrics->line_height, 12.0f * scale) + gap;
            const float width = padding * 2.0f + swatch_width + gap + widest_label;
            const float height = padding * 2.0f + row_height * visible_count - gap;
            const float left = plot_area_.x + plot_area_.width - width - gap;
            const float top = plot_area_.y + gap;
            tc_visual_color4f background = theme_.plot_background_color;
            background.a = std::max(background.a, 0.9f);
            set_rect(legend_background_, {left, top, width, height}, background);

            size_t row = 0;
            for (const auto& entry : rows) {
                const float center_y = top + padding + row * row_height + metrics->line_height * 0.5f;
                const std::vector<tc_visual_path_verb2d> verbs = {TC_VISUAL_PATH_MOVE_TO, TC_VISUAL_PATH_LINE_TO};
                const std::vector<tc_vec2f> points = {{left + padding, center_y},
                                                      {left + padding + swatch_width, center_y}};
                if (!tc_visual_path_item2d_set(
                        scene_, entry.items.swatch, path_view(verbs, points), nullptr, &entry.paint))
                    throw std::runtime_error("failed to update legend swatch");
                set_text_line_center(entry.items.label,
                                     entry.name,
                                     {left + padding + swatch_width + gap, center_y},
                                     metrics->line_height,
                                     font_size,
                                     TC_VISUAL_TEXT_ANCHOR_LEFT);
                ++row;
            }
        }

        void RetainedChart2D::create_tree() {
            root_ = create_group(tc_graphic_item_handle_invalid());
            background_ = create_rect(root_, theme_.background_color);
            plot_area_root_ = create_group(root_);
            plot_background_ = create_rect(plot_area_root_, theme_.plot_background_color);

            const tc_plot_projection_desc2d provisional = {viewport_, viewport_, range_, viewport_, pixel_scale_};
            projection_ = tc_plot_projection2d_create(scene_, &provisional);
            if (tc_plot_projection_handle2d_is_invalid(projection_))
                throw std::runtime_error("failed to create chart projection");
            grid_ = tc_plot_grid_item2d_create(scene_, projection_, nullptr, 0, nullptr, 0, theme_.grid_style);
            require(grid_, "failed to create chart grid");
            set_parent(grid_, plot_area_root_);

            series_root_ = create_group(plot_area_root_);
            annotations_root_ = create_group(plot_area_root_);
            chrome_root_ = create_group(root_);
            x_axis_root_ = create_group(chrome_root_);
            left_y_axis_.root = create_group(chrome_root_);
            x_axis_ = create_path(x_axis_root_);
            left_y_axis_.path = create_path(left_y_axis_.root);
            x_tick_labels_root_ = create_group(x_axis_root_);
            left_y_axis_.tick_root = create_group(left_y_axis_.root);
            title_item_ = create_text(chrome_root_, TC_VISUAL_TEXT_ANCHOR_CENTER);
            x_axis_label_item_ = create_text(chrome_root_, TC_VISUAL_TEXT_ANCHOR_CENTER);
            left_y_axis_.label = create_text(chrome_root_, TC_VISUAL_TEXT_ANCHOR_LEFT);
            legend_root_ = create_group(root_);
            legend_background_ = create_rect(legend_root_, theme_.plot_background_color);
            overlay_root_ = create_group(root_);

            tc_visual_scene_item_set_z_order(scene_, background_, -100);
            tc_visual_scene_item_set_z_order(scene_, plot_area_root_, 0);
            tc_visual_scene_item_set_z_order(scene_, plot_background_, 0);
            tc_visual_scene_item_set_z_order(scene_, grid_, 10);
            tc_visual_scene_item_set_z_order(scene_, series_root_, 20);
            tc_visual_scene_item_set_z_order(scene_, annotations_root_, 30);
            tc_visual_scene_item_set_z_order(scene_, chrome_root_, 40);
            tc_visual_scene_item_set_z_order(scene_, legend_root_, 50);
            tc_visual_scene_item_set_z_order(scene_, legend_background_, 0);
            tc_visual_scene_item_set_z_order(scene_, overlay_root_, 60);
        }

        bool RetainedChart2D::has_right_axis() const {
            return !tc_plot_projection_handle2d_is_invalid(right_projection_);
        }

        void RetainedChart2D::enable_right_axis() {
            if (has_right_axis())
                return;
            try {
                right_y_axis_.root = create_group(chrome_root_);
                right_y_axis_.path = create_path(right_y_axis_.root);
                right_y_axis_.tick_root = create_group(right_y_axis_.root);
                right_y_axis_.label = create_text(right_y_axis_.root, TC_VISUAL_TEXT_ANCHOR_RIGHT);
                const tc_plot_range2d range{range_.x_min, range_.x_max, right_y_min_, right_y_max_};
                const tc_plot_projection_desc2d desc{viewport_, plot_area_, range, plot_area_, pixel_scale_};
                right_projection_ = tc_plot_projection2d_create(scene_, &desc);
                if (!has_right_axis())
                    throw std::runtime_error("failed to create right chart projection");
                apply_layout();
            } catch (...) {
                if (has_right_axis())
                    tc_plot_projection2d_destroy(right_projection_);
                if (!tc_graphic_item_handle_is_invalid(right_y_axis_.root))
                    tc_visual_scene_destroy_item(scene_, right_y_axis_.root);
                right_projection_ = tc_plot_projection_handle2d_invalid();
                right_y_axis_ = {};
                throw;
            }
        }

        void RetainedChart2D::update_right_projection() {
            const tc_plot_range2d range{range_.x_min, range_.x_max, right_y_min_, right_y_max_};
            const tc_plot_projection_desc2d desc{viewport_, plot_area_, range, plot_area_, pixel_scale_};
            if (!tc_plot_projection2d_update(right_projection_, &desc))
                throw std::runtime_error("failed to update right chart projection");
        }

        void RetainedChart2D::update_right_y_axis() {
            update_right_projection();
            const auto ticks = tcplot::make_plot_axis_ticks2d(
                right_y_min_, right_y_max_, plot_area_.height, theme_.y_tick_spacing_logical_px, pixel_scale_);
            if (!ticks)
                throw std::runtime_error("failed to generate right Y ticks");
            const auto right_frame = frame(TC_CHART_Y_AXIS_RIGHT_2D);
            set_y_axis(right_y_axis_, *ticks, right_frame, true);
            update_y_tick_labels(right_y_axis_, *ticks, tick_line_height_, right_frame, true);
        }

        float RetainedChart2D::measure_axis_text(std::string_view label) const {
            const auto measured =
                tcplot::measure_plot_text2d(host_->font(), label, theme_.font_size_logical_px, pixel_scale_);
            if (!measured)
                throw std::runtime_error("failed to measure chart axis text");
            return measured->width;
        }

        float RetainedChart2D::right_axis_width(float gap, float tick_length) const {
            // Reserve one tick column independent of the current right range so
            // rescaling that axis cannot move the left series in either direction.
            // Reserve twelve columns for common numeric labels.
            float widest_character = 0.0f;
            for (const char glyph : std::string_view{"0123456789-.+e"})
                widest_character = std::max(widest_character, measure_axis_text(std::string_view{&glyph, 1}));
            const float label_width = right_y_label_.empty() ? 0.0f : measure_axis_text(right_y_label_) + gap;
            return widest_character * 12.0f + label_width + tick_length + gap * 2.0f;
        }

        void RetainedChart2D::apply_layout() {
            if (!tc_visual_scene_is_valid(scene_))
                throw std::runtime_error("chart scene is stale");
            const float scale = pixel_scale_;
            const float padding = theme_.outer_padding_logical_px * scale;
            const float gap = theme_.gap_logical_px * scale;
            const float tick_length = theme_.tick_length_logical_px * scale;
            const float tick_font_px = theme_.font_size_logical_px * scale;
            const float title_font_px = theme_.title_font_size_logical_px * scale;
            const bool polar = cartesian_range_.has_value();
            scale_->font_uri = font_uri_;
            scale_->font_size = theme_.font_size_logical_px;
            const auto fg = theme_.foreground_color, bg = theme_.plot_background_color;
            scale_->foreground = {fg.r, fg.g, fg.b, fg.a};
            scale_->background = {bg.r, bg.g, bg.b, bg.a};
            const float provisional_width = std::max(1.0f, viewport_.width - padding * 2.0f);
            const float provisional_height = std::max(1.0f, viewport_.height - padding * 2.0f);

            const tcplot::PlotFrame2D provisional(
                {viewport_.x, viewport_.y, viewport_.width, viewport_.height},
                {viewport_.x + padding, viewport_.y + padding, provisional_width, provisional_height},
                {range_.x_min, range_.x_max, range_.y_min, range_.y_max},
                {viewport_.x, viewport_.y, viewport_.width, viewport_.height},
                scale);
            const auto ticks = polar ? std::optional{tcplot::PlotTicks2D{}}
                                     : tcplot::make_plot_ticks2d(provisional,
                                                                 theme_.x_tick_spacing_logical_px,
                                                                 theme_.y_tick_spacing_logical_px);
            const auto tick_metrics =
                tcplot::measure_plot_text2d(host_->font(), "Mg", theme_.font_size_logical_px, scale);
            if (!ticks || !tick_metrics)
                throw std::runtime_error("failed to measure chart layout");
            tick_line_height_ = tick_metrics->line_height;

            float widest_y = 0.0f;
            for (const std::string& label : ticks->y.labels)
                widest_y = std::max(widest_y, measure_axis_text(label));
            float title_height = 0.0f;
            if (!title_.empty()) {
                const auto measured =
                    tcplot::measure_plot_text2d(host_->font(), title_, theme_.title_font_size_logical_px, scale);
                if (!measured)
                    throw std::runtime_error("failed to measure chart title");
                title_height = measured->line_height;
            }
            const float x_label_height = x_label_.empty() ? 0.0f : tick_metrics->line_height + gap;
            const float y_label_width = y_label_.empty() ? 0.0f : measure_axis_text(y_label_) + gap;

            const float left =
                viewport_.x + padding + (polar ? 0 : y_label_width + widest_y + tick_length + gap * 2.0f);
            const float top = viewport_.y + padding + title_height + (title_height > 0.0f ? gap : 0.0f);
            const float right = padding + (!polar && has_right_axis() ? right_axis_width(gap, tick_length) : 0.0f);
            const float bottom = padding + (polar ? 0 : tick_length + gap + tick_metrics->line_height + x_label_height);
            plot_area_ = {left,
                          top,
                          std::max(1.0f, viewport_.x + viewport_.width - left - right),
                          std::max(1.0f, viewport_.y + viewport_.height - top - bottom)};

            const tc_plot_projection_desc2d projection_desc = {viewport_, plot_area_, range_, plot_area_, scale};
            if (!tc_plot_projection2d_update(projection_, &projection_desc))
                throw std::runtime_error("failed to update chart projection");
            if (!tc_visual_scene_item_set_clip_rect(scene_, root_, visual_rect(viewport_)) ||
                !tc_visual_scene_item_set_clip_rect(scene_, plot_area_root_, visual_rect(plot_area_)))
                throw std::runtime_error("failed to update chart clipping");
            set_rect(background_, viewport_, theme_.background_color);
            set_rect(plot_background_, plot_area_, theme_.plot_background_color);

            const tcplot::PlotFrame2D exact_frame({viewport_.x, viewport_.y, viewport_.width, viewport_.height},
                                                  {plot_area_.x, plot_area_.y, plot_area_.width, plot_area_.height},
                                                  {range_.x_min, range_.x_max, range_.y_min, range_.y_max},
                                                  {plot_area_.x, plot_area_.y, plot_area_.width, plot_area_.height},
                                                  scale);
            const auto exact_ticks = polar ? std::optional{tcplot::PlotTicks2D{}}
                                           : tcplot::make_plot_ticks2d(exact_frame,
                                                                       theme_.x_tick_spacing_logical_px,
                                                                       theme_.y_tick_spacing_logical_px);
            if (!exact_ticks)
                throw std::runtime_error("failed to generate exact chart ticks");
            y_ticks_ = exact_ticks->y;
            if (!tc_graphic_item_handle_is_invalid(grid_)) {
                termin::visual::TcVisualScene scene{scene_};
                auto* grid = tcplot::resolve_plot_grid_item2d(scene, grid_);
                if (!grid)
                    throw std::runtime_error("chart grid is stale");
                grid->set_polar_scale(polar ? scale_ : nullptr);
                tcplot::update_polar_labels2d(scene,
                                              tcplot::PlotProjection2D{projection_},
                                              polar ? scale_ : nullptr,
                                              polar_labels_,
                                              25,
                                              plot_area_root_);
                if (!tc_plot_grid_item2d_set_projection(scene_, grid_, projection_) ||
                    !tc_plot_grid_item2d_set_style(scene_, grid_, theme_.grid_style) ||
                    !tc_plot_grid_item2d_set_ticks(scene_,
                                                   grid_,
                                                   exact_ticks->x.values.data(),
                                                   exact_ticks->x.values.size(),
                                                   exact_ticks->y.values.data(),
                                                   exact_ticks->y.values.size()))
                    throw std::runtime_error("failed to update chart grid");
            }
            for (auto handle : {x_axis_root_, left_y_axis_.root, right_y_axis_.root}) {
                if (!tc_graphic_item_handle_is_invalid(handle) &&
                    !tc_visual_scene_item_set_visible(scene_, handle, !polar))
                    throw std::runtime_error("failed to change chart axes visibility");
            }
            if (!polar) {
                set_x_axis(exact_ticks->x, tick_length, exact_frame);
                set_y_axis(left_y_axis_, exact_ticks->y, exact_frame, false);
                update_x_tick_labels(exact_ticks->x, exact_frame);
                update_y_tick_labels(left_y_axis_, exact_ticks->y, tick_line_height_, exact_frame, false);
            }
            set_text_line_top(title_item_,
                              title_,
                              {viewport_.x + viewport_.width * 0.5f, viewport_.y + padding},
                              title_font_px,
                              TC_VISUAL_TEXT_ANCHOR_CENTER);
            set_text_line_top(x_axis_label_item_,
                              polar ? "" : x_label_,
                              {plot_area_.x + plot_area_.width * 0.5f,
                               viewport_.y + viewport_.height - padding - tick_metrics->line_height},
                              tick_font_px,
                              TC_VISUAL_TEXT_ANCHOR_CENTER);
            set_text_line_center(left_y_axis_.label,
                                 polar ? "" : y_label_,
                                 {viewport_.x + padding, plot_area_.y + plot_area_.height * 0.5f},
                                 tick_metrics->line_height,
                                 tick_font_px,
                                 TC_VISUAL_TEXT_ANCHOR_LEFT);
            if (!polar && has_right_axis()) {
                update_right_y_axis();
                set_text_line_center(right_y_axis_.label,
                                     right_y_label_,
                                     {viewport_.x + viewport_.width - padding, plot_area_.y + plot_area_.height * 0.5f},
                                     tick_line_height_,
                                     tick_font_px,
                                     TC_VISUAL_TEXT_ANCHOR_RIGHT);
            }
            update_legend();
            ++layout_revision_;
        }

        void RetainedChart2D::apply_x_range() {
            if (!tc_visual_scene_is_valid(scene_))
                throw std::runtime_error("chart scene is stale");

            const tc_plot_projection_desc2d projection_desc = {viewport_, plot_area_, range_, plot_area_, pixel_scale_};
            if (!tc_plot_projection2d_update(projection_, &projection_desc))
                throw std::runtime_error("failed to update chart X projection");
            if (has_right_axis())
                update_right_projection();

            const tcplot::PlotFrame2D frame({viewport_.x, viewport_.y, viewport_.width, viewport_.height},
                                            {plot_area_.x, plot_area_.y, plot_area_.width, plot_area_.height},
                                            {range_.x_min, range_.x_max, range_.y_min, range_.y_max},
                                            {plot_area_.x, plot_area_.y, plot_area_.width, plot_area_.height},
                                            pixel_scale_);
            const auto x_ticks = tcplot::make_plot_axis_ticks2d(
                range_.x_min, range_.x_max, plot_area_.width, theme_.x_tick_spacing_logical_px, pixel_scale_);
            if (!x_ticks)
                throw std::runtime_error("failed to generate chart X ticks");

            if (!tc_graphic_item_handle_is_invalid(grid_) &&
                (!tc_plot_grid_item2d_set_projection(scene_, grid_, projection_) ||
                 !tc_plot_grid_item2d_set_ticks(scene_,
                                                grid_,
                                                x_ticks->values.data(),
                                                x_ticks->values.size(),
                                                y_ticks_.values.data(),
                                                y_ticks_.values.size())))
                throw std::runtime_error("failed to update chart X grid");

            const float tick_length = theme_.tick_length_logical_px * pixel_scale_;
            set_x_axis(*x_ticks, tick_length, frame);
            update_x_tick_labels(*x_ticks, frame);
            ++layout_revision_;
        }

        void RetainedChart2D::set_rect(tc_graphic_item_handle item, tc_plot_rect2d rect, tc_visual_color4f color) {
            if (tc_graphic_item_handle_is_invalid(item))
                return;
            if (!tc_visual_rect_item2d_set(scene_, item, visual_rect(rect), fill(color), nullptr))
                throw std::runtime_error("failed to update chart rectangle");
        }

        void RetainedChart2D::set_text(tc_graphic_item_handle item,
                                       const std::string& text,
                                       tc_vec2f origin,
                                       float size,
                                       tc_visual_text_anchor2d anchor) {
            if (tc_graphic_item_handle_is_invalid(item))
                return;
            const bool visible = !text.empty();
            const tc_visual_text_desc2d desc = {visible ? text.c_str() : " ",
                                                font_uri_.c_str(),
                                                origin,
                                                size,
                                                theme_.foreground_color,
                                                anchor,
                                                visual_bounds(viewport_)};
            if (!tc_visual_text_item2d_set(scene_, item, &desc) ||
                !tc_visual_scene_item_set_visible(scene_, item, visible))
                throw std::runtime_error("failed to update chart text");
        }

        void RetainedChart2D::set_text_line_top(tc_graphic_item_handle item,
                                                const std::string& text,
                                                tc_vec2f origin,
                                                float size,
                                                tc_visual_text_anchor2d anchor) {
            if (anchor == TC_VISUAL_TEXT_ANCHOR_CENTER)
                origin.y += size * 0.5f;
            set_text(item, text, origin, size, anchor);
        }

        void RetainedChart2D::set_text_line_center(tc_graphic_item_handle item,
                                                   const std::string& text,
                                                   tc_vec2f origin,
                                                   float line_height,
                                                   float size,
                                                   tc_visual_text_anchor2d anchor) {
            origin.y -= line_height * 0.5f;
            set_text_line_top(item, text, origin, size, anchor);
        }

        void RetainedChart2D::set_x_axis(const tcplot::PlotAxisTicks2D& ticks,
                                         float tick_length,
                                         const tcplot::PlotFrame2D& frame) {
            tc_visual_stroke_paint2d paint = stroke(theme_.axis_color, theme_.axis_width_logical_px * pixel_scale_);
            if (!tc_graphic_item_handle_is_invalid(x_axis_)) {
                std::vector<tc_visual_path_verb2d> verbs;
                std::vector<tc_vec2f> points;
                append_path_line(verbs,
                                 points,
                                 plot_area_.x,
                                 plot_area_.y + plot_area_.height,
                                 plot_area_.x + plot_area_.width,
                                 plot_area_.y + plot_area_.height);
                for (double value : ticks.values) {
                    const auto p = frame.data_to_pixel(value, range_.y_min);
                    append_path_line(verbs,
                                     points,
                                     p.x,
                                     plot_area_.y + plot_area_.height,
                                     p.x,
                                     plot_area_.y + plot_area_.height + tick_length);
                }
                if (!tc_visual_path_item2d_set(scene_, x_axis_, path_view(verbs, points), nullptr, &paint))
                    throw std::runtime_error("failed to update X axis");
            }
        }

        float RetainedChart2D::y_axis_x(bool right) const {
            return right ? plot_area_.x + plot_area_.width : plot_area_.x;
        }

        void RetainedChart2D::set_y_axis(const YAxisChrome& axis,
                                         const tcplot::PlotAxisTicks2D& ticks,
                                         const tcplot::PlotFrame2D& frame,
                                         bool right) {
            tc_visual_stroke_paint2d paint = stroke(theme_.axis_color, theme_.axis_width_logical_px * pixel_scale_);
            if (!tc_graphic_item_handle_is_invalid(axis.path)) {
                const float x = y_axis_x(right);
                const float tick_offset = (right ? 1.0f : -1.0f) * theme_.tick_length_logical_px * pixel_scale_;
                std::vector<tc_visual_path_verb2d> verbs;
                std::vector<tc_vec2f> points;
                append_path_line(verbs, points, x, plot_area_.y, x, plot_area_.y + plot_area_.height);
                for (double value : ticks.values) {
                    const auto p = frame.data_to_pixel(range_.x_min, value);
                    append_path_line(verbs, points, x, p.y, x + tick_offset, p.y);
                }
                if (!tc_visual_path_item2d_set(scene_, axis.path, path_view(verbs, points), nullptr, &paint))
                    throw std::runtime_error("failed to update Y axis");
            }
        }

        void RetainedChart2D::ensure_tick_pool(std::vector<tc_graphic_item_handle>& pool,
                                               size_t count,
                                               tc_graphic_item_handle parent,
                                               tc_visual_text_anchor2d anchor) {
            while (pool.size() < count)
                pool.push_back(create_text(parent, anchor));
            for (size_t index = 0; index < pool.size(); ++index)
                tc_visual_scene_item_set_visible(scene_, pool[index], index < count);
        }

        void RetainedChart2D::update_x_tick_labels(const tcplot::PlotAxisTicks2D& ticks,
                                                   const tcplot::PlotFrame2D& frame) {
            ensure_tick_pool(x_tick_labels_, ticks.values.size(), x_tick_labels_root_, TC_VISUAL_TEXT_ANCHOR_CENTER);
            const float gap = theme_.gap_logical_px * pixel_scale_;
            const float tick_length = theme_.tick_length_logical_px * pixel_scale_;
            const float font_size = theme_.font_size_logical_px * pixel_scale_;
            for (size_t index = 0; index < ticks.values.size(); ++index) {
                const auto p = frame.data_to_pixel(ticks.values[index], range_.y_min);
                set_text_line_top(x_tick_labels_[index],
                                  ticks.labels[index],
                                  {p.x, plot_area_.y + plot_area_.height + tick_length + gap},
                                  font_size,
                                  TC_VISUAL_TEXT_ANCHOR_CENTER);
            }
        }

        void RetainedChart2D::update_y_tick_labels(YAxisChrome& axis,
                                                   const tcplot::PlotAxisTicks2D& ticks,
                                                   float line_height,
                                                   const tcplot::PlotFrame2D& frame,
                                                   bool right) {
            const auto anchor = right ? TC_VISUAL_TEXT_ANCHOR_LEFT : TC_VISUAL_TEXT_ANCHOR_RIGHT;
            ensure_tick_pool(axis.tick_labels, ticks.values.size(), axis.tick_root, anchor);
            const float gap = theme_.gap_logical_px * pixel_scale_;
            const float tick_length = theme_.tick_length_logical_px * pixel_scale_;
            const float font_size = theme_.font_size_logical_px * pixel_scale_;
            const float label_x = y_axis_x(right) + (right ? 1.0f : -1.0f) * (tick_length + gap);
            for (size_t index = 0; index < ticks.values.size(); ++index) {
                const auto p = frame.data_to_pixel(range_.x_min, ticks.values[index]);
                set_text_line_center(
                    axis.tick_labels[index], ticks.labels[index], {label_x, p.y}, line_height, font_size, anchor);
            }
        }

        RetainedChart2D::PartSlot RetainedChart2D::replaceable_part(tc_chart2d_part part_id) {
            switch (part_id) {
            case TC_CHART2D_PART_BACKGROUND:
                return {&background_, &root_, kRectType, -100};
            case TC_CHART2D_PART_PLOT_BACKGROUND:
                return {&plot_background_, &plot_area_root_, kRectType, 0};
            case TC_CHART2D_PART_GRID:
                return {&grid_, &plot_area_root_, kGridType, 10};
            case TC_CHART2D_PART_X_AXIS:
                return {&x_axis_, &x_axis_root_, kPathType, 0};
            case TC_CHART2D_PART_Y_AXIS:
                return {&left_y_axis_.path, &left_y_axis_.root, kPathType, 0};
            case TC_CHART2D_PART_RIGHT_Y_AXIS:
                if (has_right_axis())
                    return {&right_y_axis_.path, &right_y_axis_.root, kPathType, 0};
                return {};
            case TC_CHART2D_PART_TITLE:
                return {&title_item_, &chrome_root_, kTextType, 30};
            case TC_CHART2D_PART_X_AXIS_LABEL:
                return {&x_axis_label_item_, &chrome_root_, kTextType, 30};
            case TC_CHART2D_PART_Y_AXIS_LABEL:
                return {&left_y_axis_.label, &chrome_root_, kTextType, 30};
            case TC_CHART2D_PART_RIGHT_Y_AXIS_LABEL:
                if (has_right_axis())
                    return {&right_y_axis_.label, &right_y_axis_.root, kTextType, 30};
                return {};
            default:
                return {};
            }
        }

        tc_graphic_item_handle RetainedChart2D::adopt_series(tc_graphic_item_handle item) {
            if (tc_graphic_item_handle_is_invalid(item))
                return item;
            const size_t index = tc_visual_scene_item_child_count(scene_, series_root_);
            if (!tc_visual_scene_item_set_parent(scene_, item, series_root_, index)) {
                tc_visual_scene_destroy_item(scene_, item);
                return tc_graphic_item_handle_invalid();
            }
            return item;
        }

        std::optional<tcplot::PlotRange2D> RetainedChart2D::series_item_bounds(tc_graphic_item_handle handle) const {
            termin::visual::TcVisualScene owner{scene_};
            if (const auto* heatmap = tcplot::resolve_plot_heatmap_item2d(owner, handle))
                return heatmap->bounds();
            if (const auto* plot = tcplot::resolve_scientific_series2d(owner, handle))
                return plot->data_bounds();
            double x_min = std::numeric_limits<double>::infinity();
            double x_max = -std::numeric_limits<double>::infinity();
            double y_min = std::numeric_limits<double>::infinity();
            double y_max = -std::numeric_limits<double>::infinity();
            bool found = false;
            termin::visual::TcVisualScene scene{scene_};
            std::span<const double> x;
            std::span<const double> y;
            if (const auto* line = tcplot::resolve_plot_line_series_item2d(scene, handle)) {
                x = line->x();
                y = line->y();
            } else if (const auto* scatter = tcplot::resolve_plot_scatter_series_item2d(scene, handle)) {
                x = scatter->x();
                y = scatter->y();
            } else
                return std::nullopt;
            const size_t point_count = std::min(x.size(), y.size());
            for (size_t point = 0; point < point_count; ++point) {
                if (!std::isfinite(x[point]) || !std::isfinite(y[point]))
                    continue;
                x_min = std::min(x_min, x[point]);
                x_max = std::max(x_max, x[point]);
                y_min = std::min(y_min, y[point]);
                y_max = std::max(y_max, y[point]);
                found = true;
            }
            if (!found)
                return std::nullopt;
            return tcplot::PlotRange2D{x_min, x_max, y_min, y_max};
        }

        void RetainedChart2D::extend_bounds(std::optional<tcplot::PlotRange2D>& total,
                                            const std::optional<tcplot::PlotRange2D>& bounds) {
            if (!bounds)
                return;
            if (!total) {
                total = bounds;
                return;
            }
            total = tcplot::PlotRange2D{
                std::min(total->x_min(), bounds->x_min()),
                std::max(total->x_max(), bounds->x_max()),
                std::min(total->y_min(), bounds->y_min()),
                std::max(total->y_max(), bounds->y_max()),
            };
        }

        RetainedChart2D::SeriesBounds RetainedChart2D::series_bounds() const {
            SeriesBounds result;
            termin::visual::TcVisualScene scene{scene_};
            for (const SeriesSlot& slot : series_) {
                const tc_graphic_item* item = scene.resolve(slot.item);
                if (!slot.alive || item == nullptr || !scene.effective_visible(*item))
                    continue;
                auto& bounds = slot.axis == TC_CHART_Y_AXIS_RIGHT_2D ? result.right : result.left;
                extend_bounds(bounds, series_item_bounds(slot.item));
            }
            return result;
        }

        void RetainedChart2D::cleanup() {
            if (has_right_axis()) {
                tc_plot_projection2d_destroy(right_projection_);
                right_projection_ = tc_plot_projection_handle2d_invalid();
            }
            if (!tc_plot_projection_handle2d_is_invalid(projection_)) {
                tc_plot_projection2d_destroy(projection_);
                projection_ = tc_plot_projection_handle2d_invalid();
            }
            if (tc_visual_scene_is_valid(scene_)) {
                if (owns_scene_)
                    tc_visual_scene_destroy(scene_);
                else if (!tc_graphic_item_handle_is_invalid(root_))
                    tc_visual_scene_destroy_item(scene_, root_);
            }
            scene_ = {};
            root_ = tc_graphic_item_handle_invalid();
        }

    } // namespace detail
} // namespace tcplot

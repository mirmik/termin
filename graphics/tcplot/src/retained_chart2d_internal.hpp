#pragma once

#include "tcplot/chart_interaction2d.hpp"
#include "tcplot/plot_layout2d.hpp"
#include "tcplot/scientific_series2d.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace tcplot {
    class GpuHost;
}

namespace tcplot::detail {

    class RetainedChart2D {
    public:
        RetainedChart2D(tcplot::GpuHost& host,
                        tc_visual_scene_handle scene,
                        bool owns_scene,
                        tc_plot_rect2d viewport,
                        tc_plot_range2d range,
                        std::string font_uri,
                        float pixel_scale,
                        tc_chart2d_theme theme);

        ~RetainedChart2D();
        RetainedChart2D(const RetainedChart2D&) = delete;
        RetainedChart2D& operator=(const RetainedChart2D&) = delete;
        tc_visual_scene_handle scene() const;
        tc_plot_projection_handle2d projection() const;
        tc_plot_range2d range() const;
        std::pair<double, double> y_axis_range(tc_chart_y_axis2d axis) const;
        tc_chart2d_theme theme() const;
        tc_chart2d_layout layout() const;
        tc_graphic_item_handle part(tc_chart2d_part value) const;
        void set_viewport(tc_plot_rect2d viewport, float pixel_scale);
        void set_range(tc_plot_range2d range);
        void set_y_axis_range(tc_chart_y_axis2d axis, double minimum, double maximum);
        void set_x_range(double x_min, double x_max);
        void set_frame(tc_plot_rect2d viewport, float pixel_scale, tc_plot_range2d range);
        void fit(double padding_fraction, bool fit_x, bool fit_y);
        bool pointer_down(float x, float y, int button);
        bool pointer_move(float x, float y);
        bool pointer_up(int button);
        bool wheel(float x, float y, float steps, bool x_only);
        void cancel_interaction();
        void set_theme(tc_chart2d_theme theme);
        void set_title(std::string value);
        void set_x_label(std::string value);
        void set_y_label(std::string value);
        void set_right_y_label(std::string value);
        bool replace_part(tc_chart2d_part part_id, tc_graphic_item_handle replacement);
        bool remove_part(tc_chart2d_part part_id);
        tc_graphic_item_handle add_line(
            const double* x, const double* y, const double* scalar, size_t count, tc_plot_line_style_state2d style);
        tc_graphic_item_handle
        add_scatter(const double* x, const double* y, size_t count, tc_plot_scatter_style_state2d style);
        bool remove_series(tc_graphic_item_handle item);
        tc_chart_series_handle2d add_named_line(std::string name,
                                                bool show_in_legend,
                                                const double* x,
                                                const double* y,
                                                const double* scalar,
                                                size_t count,
                                                tc_plot_line_style_state2d style,
                                                tc_chart_y_axis2d axis = TC_CHART_Y_AXIS_LEFT_2D);
        tc_chart_series_handle2d add_named_scatter(std::string name,
                                                   bool show_in_legend,
                                                   const double* x,
                                                   const double* y,
                                                   size_t count,
                                                   tc_plot_scatter_style_state2d style);
        bool series_valid(tc_chart_series_handle2d series) const;
        tc_chart_series_handle2d add_named_heatmap(std::string name,
                                                   bool show_in_legend,
                                                   const double* values,
                                                   size_t count,
                                                   uint32_t rows,
                                                   uint32_t columns,
                                                   tc_plot_range2d bounds,
                                                   tc_plot_heatmap_style2d style);
        tc_chart_series_handle2d add_scientific(std::string name,
                                                bool legend,
                                                const tcplot::ScientificData2D& data,
                                                const tcplot::ScientificStyle2D& style);
        const tcplot::ScientificSeriesItem2D& scientific(tc_chart_series_handle2d series) const;

        template <class Update> bool update_scientific(tc_chart_series_handle2d series, Update update) {
            auto& item = const_cast<tcplot::ScientificSeriesItem2D&>(scientific(series));
            update(item);
            update_legend();
            return true;
        }

        std::optional<tc_plot_scientific_hit2d>
        scientific_nearest(tc_chart_series_handle2d series, float x, float y, float tolerance) const;
        void set_polar_axes(const tc_plot_polar_axes2d& axes);
        tc_plot_polar_axes2d polar_axes() const;
        bool set_heatmap_series_style(tc_chart_series_handle2d series, tc_plot_heatmap_style2d style);
        bool series_snapshot(tc_chart_series_handle2d series, tc_chart_series_snapshot2d& snapshot) const;
        const std::string* series_name(tc_chart_series_handle2d series) const;
        bool set_series_name(tc_chart_series_handle2d series, std::string name);
        bool set_series_visible(tc_chart_series_handle2d series, bool visible);
        bool set_series_legend_visible(tc_chart_series_handle2d series, bool show);
        bool set_line_series_style(tc_chart_series_handle2d series, tc_plot_line_style_state2d style);
        bool set_scatter_series_style(tc_chart_series_handle2d series, tc_plot_scatter_style_state2d style);
        bool remove_semantic_series(tc_chart_series_handle2d series);

    private:
        bool has_series() const;
        void require_cartesian() const;
        void restore_cartesian();
        tcplot::PlotFrame2D frame(tc_chart_y_axis2d axis = TC_CHART_Y_AXIS_LEFT_2D) const;
        static tc_plot_range2d c_range(const tcplot::PlotRange2D& value);
        void apply_navigation(const tcplot::PlotRange2D& left, const std::optional<tcplot::PlotRange2D>& right);

        struct YAxisChrome {
            tc_graphic_item_handle root = tc_graphic_item_handle_invalid();
            tc_graphic_item_handle path = tc_graphic_item_handle_invalid();
            tc_graphic_item_handle tick_root = tc_graphic_item_handle_invalid();
            tc_graphic_item_handle label = tc_graphic_item_handle_invalid();
            std::vector<tc_graphic_item_handle> tick_labels;
        };

        struct PartSlot {
            tc_graphic_item_handle* handle = nullptr;
            tc_graphic_item_handle* parent = nullptr;
            const char* type = nullptr;
            int64_t z_order = 0;
        };

        struct LegendRow {
            tc_graphic_item_handle group, swatch, label;
        };

        struct SeriesSlot {
            uint32_t index = 0;
            uint32_t generation = 1;
            bool alive = false;
            tc_chart_series_kind2d kind = TC_CHART_SERIES_INVALID_2D;
            tc_graphic_item_handle item = tc_graphic_item_handle_invalid();
            std::string name;
            bool show_in_legend = false;
            tc_chart_y_axis2d axis = TC_CHART_Y_AXIS_LEFT_2D;
            std::vector<LegendRow> legend_rows;
        };
        SeriesSlot& allocate_series(tc_chart_series_kind2d kind);
        void rollback_series_allocation(SeriesSlot& slot);
        tc_chart_series_handle2d series_handle(const SeriesSlot& slot) const;
        SeriesSlot* resolve_series_slot(tc_chart_series_handle2d series);
        SeriesSlot* resolve_series(tc_chart_series_handle2d series);
        const SeriesSlot* resolve_series(tc_chart_series_handle2d series) const;
        void require(tc_graphic_item_handle handle, const char* operation);
        void set_parent(tc_graphic_item_handle child, tc_graphic_item_handle parent);
        tc_graphic_item_handle create_group(tc_graphic_item_handle parent);
        tc_graphic_item_handle create_rect(tc_graphic_item_handle parent, tc_visual_color4f color);
        tc_graphic_item_handle create_path(tc_graphic_item_handle parent);
        tc_graphic_item_handle create_text(tc_graphic_item_handle parent, tc_visual_text_anchor2d anchor);
        void clear_legend(SeriesSlot& slot, size_t keep = 0);
        LegendRow create_legend_row();
        tc_visual_stroke_paint2d legend_stroke(const SeriesSlot& slot) const;
        void update_legend();
        void create_tree();
        bool has_right_axis() const;
        void enable_right_axis();
        void update_right_projection();
        void update_right_y_axis();
        float measure_axis_text(std::string_view label) const;
        float right_axis_width(float gap, float tick_length) const;
        void apply_layout();
        void apply_x_range();
        void set_rect(tc_graphic_item_handle item, tc_plot_rect2d rect, tc_visual_color4f color);
        void set_text(tc_graphic_item_handle item,
                      const std::string& text,
                      tc_vec2f origin,
                      float size,
                      tc_visual_text_anchor2d anchor);
        // Left/Right anchors use the top of the font's line cell. Center
        // additionally subtracts half the requested font size in the renderer.
        // Keep that anchor convention at this boundary; chart layout uses
        // measured line boxes rather than treating origins as baselines.
        void set_text_line_top(tc_graphic_item_handle item,
                               const std::string& text,
                               tc_vec2f origin,
                               float size,
                               tc_visual_text_anchor2d anchor);
        void set_text_line_center(tc_graphic_item_handle item,
                                  const std::string& text,
                                  tc_vec2f origin,
                                  float line_height,
                                  float size,
                                  tc_visual_text_anchor2d anchor);
        void set_x_axis(const tcplot::PlotAxisTicks2D& ticks, float tick_length, const tcplot::PlotFrame2D& frame);
        float y_axis_x(bool right) const;
        void set_y_axis(const YAxisChrome& axis,
                        const tcplot::PlotAxisTicks2D& ticks,
                        const tcplot::PlotFrame2D& frame,
                        bool right);
        void ensure_tick_pool(std::vector<tc_graphic_item_handle>& pool,
                              size_t count,
                              tc_graphic_item_handle parent,
                              tc_visual_text_anchor2d anchor);
        void update_x_tick_labels(const tcplot::PlotAxisTicks2D& ticks, const tcplot::PlotFrame2D& frame);
        void update_y_tick_labels(YAxisChrome& axis,
                                  const tcplot::PlotAxisTicks2D& ticks,
                                  float line_height,
                                  const tcplot::PlotFrame2D& frame,
                                  bool right);
        PartSlot replaceable_part(tc_chart2d_part part_id);
        tc_graphic_item_handle adopt_series(tc_graphic_item_handle item);
        std::optional<tcplot::PlotRange2D> series_item_bounds(tc_graphic_item_handle handle) const;
        static void extend_bounds(std::optional<tcplot::PlotRange2D>& total,
                                  const std::optional<tcplot::PlotRange2D>& bounds);

        struct SeriesBounds {
            std::optional<tcplot::PlotRange2D> left;
            std::optional<tcplot::PlotRange2D> right;
        };
        SeriesBounds series_bounds() const;
        void cleanup();

        tcplot::GpuHost* host_ = nullptr;
        tc_visual_scene_handle scene_{};
        bool owns_scene_ = false;
        tc_plot_rect2d viewport_{};
        tc_plot_rect2d plot_area_{};
        tc_plot_range2d range_{};
        std::optional<tc_plot_range2d> cartesian_range_;
        std::optional<tcplot::PlotRange2D> configured_polar_;
        std::shared_ptr<tcplot::PolarScale2D> scale_ = std::make_shared<tcplot::PolarScale2D>();
        double right_y_min_ = 0.0;
        double right_y_max_ = 1.0;
        std::string font_uri_;
        float pixel_scale_ = 1.0f;
        float tick_line_height_ = 0.0f;
        tc_chart2d_theme theme_{};
        tcplot::PlotAxisTicks2D y_ticks_{};
        std::string title_;
        std::string x_label_;
        std::string y_label_;
        std::string right_y_label_;
        uint64_t chart_id_;
        uint64_t layout_revision_ = 0;
        tcplot::ChartInteraction2D interaction_{};
        tcplot::ChartInteraction2D right_interaction_{};
        tc_plot_projection_handle2d projection_ = tc_plot_projection_handle2d_invalid();
        tc_plot_projection_handle2d right_projection_ = tc_plot_projection_handle2d_invalid();
        tc_graphic_item_handle root_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle background_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle plot_area_root_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle plot_background_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle grid_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle polar_labels_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle series_root_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle annotations_root_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle chrome_root_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle x_axis_root_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle x_axis_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle x_tick_labels_root_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle title_item_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle x_axis_label_item_ = tc_graphic_item_handle_invalid();
        YAxisChrome left_y_axis_;
        YAxisChrome right_y_axis_;
        tc_graphic_item_handle legend_root_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle legend_background_ = tc_graphic_item_handle_invalid();
        tc_graphic_item_handle overlay_root_ = tc_graphic_item_handle_invalid();
        std::vector<tc_graphic_item_handle> x_tick_labels_;
        std::vector<SeriesSlot> series_;
        std::vector<uint32_t> free_series_;
    };

} // namespace tcplot::detail

#pragma once

#include "scientific_drawing.hpp"
#include "tcplot/plot_series_item2d.hpp"

namespace tcplot::detail {

    struct HistogramSeries {
        using Style = tc_plot_histogram_style2d;
        static constexpr auto kind = TC_CHART_SERIES_HISTOGRAM_2D;
        Style style{};
        std::optional<PlotRange2D> bounds;
        std::vector<tc_plot_histogram_bin2d> bins;

        explicit HistogramSeries(tc_plot_histogram_data2d data);
        void set_style(Style value);
        bool paint(Paint& context, const PlotFrame2D& frame, const PolarScale2D&) const;
        void nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D&) const;
        tc_plot_color2d color() const { return style.fill.a > 0 ? style.fill : style.outline; }
    };

    struct Measurements : Samples {
        PlotProjection2D projection;
        std::unique_ptr<PlotScatterSeriesItem2D> markers;
        PlotSegments2D bars;

        Measurements(PlotProjection2D proj, tc_plot_xy2d xy);
        bool draw_markers(Paint& context, float dpi, tc_plot_color2d color, float diameter) const;
    };

    struct StemSeries : Measurements {
        using Style = tc_plot_stem_style2d;
        static constexpr auto kind = TC_CHART_SERIES_STEM_2D;
        Style style{};

        StemSeries(PlotProjection2D projection, tc_plot_stem_data2d data);
        void set_style(Style value);
        bool paint(Paint& context, const PlotFrame2D& frame, const PolarScale2D&);
        void nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D&) const;
        tc_plot_color2d color() const { return style.width_px ? style.color : style.marker_color; }
    };

    struct ErrorbarSeries : Measurements {
        using Style = tc_plot_errorbar_style2d;
        static constexpr auto kind = TC_CHART_SERIES_ERRORBAR_2D;
        Style style{};
        bool horizontal, vertical;
        std::vector<tc_plot_range2d> intervals;
        PlotSegments2D caps;
        std::unique_ptr<PlotLineSeriesItem2D> connection;

        ErrorbarSeries(PlotProjection2D projection, tc_plot_errorbar_data2d data);
        void set_style(Style value);
        bool paint(Paint& context, const PlotFrame2D& frame, const PolarScale2D&);
        void nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D&) const;
        tc_plot_color2d color() const { return style.width_px ? style.color : style.marker_color; }
    };

} // namespace tcplot::detail

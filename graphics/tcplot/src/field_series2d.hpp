#pragma once

#include "scientific_drawing.hpp"

namespace tcplot::detail {

    struct SectionSeries {
        using Style = tc_plot_cross_sections_style2d;
        static constexpr auto kind = TC_CHART_SERIES_CROSS_SECTIONS_2D;

        struct Slice {
            Profile profile;
            PlotSegments2D curve;
            std::string name;
            tc_plot_profile_style2d style;
            std::optional<PlotRange2D> bounds;
            std::vector<std::size_t> isolated;
        };

        Style style{};
        ProfileAxis axis;
        std::vector<double> positions;
        std::vector<Slice> slices;
        std::optional<PlotRange2D> bounds;

        SectionSeries(PlotProjection2D projection, tc_plot_cross_sections_data2d data);
        void set_style(Style value);
        void set_profile(std::size_t index, const char* name, const tc_plot_profile_style2d* value);
        void inherit_styles(const SectionSeries& previous);
        void fit_visible();
        bool paint(Paint& context, const PlotFrame2D&, const PolarScale2D&);
        void nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D&) const;
        tc_plot_color2d color() const;
    };

    struct ContourSeries {
        using Style = tc_plot_contour_style2d;
        static constexpr auto kind = TC_CHART_SERIES_CONTOUR_2D;

        Style style{};
        std::vector<ContourLevel> contours;
        std::vector<PlotSegments2D> curves;
        std::vector<double> levels;
        std::optional<PlotRange2D> bounds;
        double low{}, high{};

        ContourSeries(PlotProjection2D projection, tc_plot_contour_data2d data);
        void set_style(Style value);
        bool paint(Paint& context, const PlotFrame2D& frame, const PolarScale2D& scale);
        void nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D&) const;
        tc_plot_color2d color(double t = 0.5) const;
    };

} // namespace tcplot::detail

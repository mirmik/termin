#pragma once

#include "tcplot/plot_projection2d.hpp"
#include "tcplot/scientific_series2d.h"

#include <termin_visual_scene/native_graphic_item2d.hpp>

#include <memory>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace tcplot {

    // Both chart hosts pass the same short-lived data views to the native item.
    // No array storage from a binding is retained after creation or set_data.
    using ScientificData2D = std::variant<tc_plot_polar_data2d,
                                          tc_plot_histogram_data2d,
                                          tc_plot_stem_data2d,
                                          tc_plot_errorbar_data2d,
                                          tc_plot_cross_sections_data2d,
                                          tc_plot_contour_data2d>;
    using ScientificStyle2D = std::variant<tc_plot_polar_style2d,
                                           tc_plot_histogram_style2d,
                                           tc_plot_stem_style2d,
                                           tc_plot_errorbar_style2d,
                                           tc_plot_cross_sections_style2d,
                                           tc_plot_contour_style2d>;

    // Shared by the grid and curves in one chart. The projection's Y range is
    // the live radial range, including changes made by Fit and wheel zoom.
    struct TCPLOT_API PolarScale2D {
        double zero_angle_rad = 0.0;
        bool clockwise = false;
        bool labels_in_degrees = true;
        std::uint32_t angular_ticks = 12;
        std::uint32_t radial_ticks = 4;
        std::string font_uri;
        termin::SrgbColor foreground{0.85f, 0.85f, 0.85f, 1};
        termin::SrgbColor background{0.10f, 0.10f, 0.10f, 1};
        float font_size = 12.0f;

        void configure(const tc_plot_polar_axes2d& axes);
        static PlotRange2D fit(std::optional<PlotRange2D> bounds, double padding = 0.05);
        tc_plot_polar_axes2d snapshot(const PlotRange2D& range) const;
        bool paint(termin::visual::GraphicItemPaintContext2D& context, const PlotFrame2D& frame,
                   termin::SrgbColor color, float width) const;
        std::optional<PlotRange2D> zoom(const PlotFrame2D& frame, float x, float y, float steps) const;
    };

    // The grid goes behind the curves. Radial labels have their own foreground
    // layer so that a curve through a label never makes the number illegible.
    TCPLOT_API void update_polar_labels2d(termin::visual::TcVisualScene scene, PlotProjection2D projection,
                                          std::shared_ptr<const PolarScale2D> scale, tc_graphic_item_handle& labels,
                                          std::int64_t z_order, tc_graphic_item_handle parent = tc_graphic_item_handle_invalid());

    struct PlotProfileView2D {
        double coordinate;
        std::span<const double> x, y;
        const std::string& name;
        tc_plot_profile_style2d style;
    };

    struct PlotLegendEntry2D {
        std::string name;
        tc_plot_color2d color;
    };

    class TCPLOT_API ScientificSeriesItem2D final : public termin::visual::NativeGraphicItem2D {
    public:
        static constexpr const char* type_name_2d = "tcplot.ScientificSeriesItem2D";

        ScientificSeriesItem2D(PlotProjection2D projection, const ScientificData2D& data,
                               const ScientificStyle2D& style, std::shared_ptr<const PolarScale2D> scale);
        ~ScientificSeriesItem2D() override;

        tc_chart_series_kind2d kind() const;
        ScientificStyle2D style() const;
        void set_data(const ScientificData2D& data);
        void set_style(const ScientificStyle2D& style);
        std::optional<PlotRange2D> data_bounds() const;
        tc_plot_color2d legend_color() const;
        std::vector<PlotLegendEntry2D> legend_entries(const std::string& name) const;
        std::optional<tc_plot_scientific_hit2d> nearest(float x, float y, float max_distance_px) const;
        std::span<const tc_plot_histogram_bin2d> histogram_bins() const;
        std::span<const double> contour_levels() const;
        std::size_t profile_count() const;
        PlotProfileView2D profile(std::size_t index) const;
        void set_profile(std::size_t index, const char* name, const tc_plot_profile_style2d* style);

        std::optional<termin::Bounds2f> local_bounds() const override;
        bool paint(termin::visual::GraphicItemPaintContext2D& context) const override;
        bool hit_test(termin::Vec2f point, float tolerance) const override;

    private:
        struct State;
        std::unique_ptr<State> state_;
        PlotProjection2D projection_;
        std::shared_ptr<const PolarScale2D> scale_;
    };

    TCPLOT_API ScientificSeriesItem2D* resolve_scientific_series2d(termin::visual::TcVisualScene& scene,
                                                                   tc_graphic_item_handle handle);

} // namespace tcplot

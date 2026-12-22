#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <utility>

#include <tcplot/plot_series_item2d.hpp>
#include <tcplot/plot_annotations2d.hpp>
#include <tcplot/scientific_series2d.hpp>
#include <termin/gui_native/native_widget.hpp>

#include "tcplot/gui_native/export.h"

namespace tcplot::gui_native {

    class TCPLOT_GUI_NATIVE_API Plot2D final : public termin::gui_native::NativeWidget {
    public:
        Plot2D();
        ~Plot2D() override;

        Plot2D(const Plot2D&) = delete;
        Plot2D& operator=(const Plot2D&) = delete;

        [[nodiscard]] const std::string& title() const noexcept;
        void set_title(std::string title);
        [[nodiscard]] const std::string& x_label() const noexcept;
        void set_x_label(std::string label);
        [[nodiscard]] const std::string& y_label() const noexcept;
        void set_y_label(std::string label);

        [[nodiscard]] bool auto_fit() const noexcept;
        void set_auto_fit(bool enabled);
        void set_view(double x_min, double x_max, double y_min, double y_max);

        [[nodiscard]] std::size_t line_count() const noexcept;
        std::size_t add_line();
        std::size_t add_line(PlotLineSeriesStyle2D style);
        bool set_line_data(std::size_t index, std::span<const double> x, std::span<const double> y);
        bool append_line_data(std::size_t index, std::span<const double> x, std::span<const double> y);
        void clear_lines();

        [[nodiscard]] std::size_t scatter_count() const noexcept;
        std::size_t add_scatter(PlotScatterSeriesStyle2D style);
        bool set_scatter_data(std::size_t index, std::span<const double> x, std::span<const double> y);
        void clear_scatters();

        using SeriesHandle = tc_graphic_item_handle;
        SeriesHandle add_scientific(const ScientificData2D& data, const ScientificStyle2D& style,
                                    std::string name = {}, bool legend = true);
        SeriesHandle add_polar(const tc_plot_polar_data2d& data,
                                 tc_plot_polar_style2d style = tc_plot_polar_default_style2d(),
                                 std::string name = {}, bool legend = true) {
            return add_scientific(data, style, std::move(name), legend);
        }
        SeriesHandle add_histogram(const tc_plot_histogram_data2d& data,
                                 tc_plot_histogram_style2d style = tc_plot_histogram_default_style2d(),
                                 std::string name = {}, bool legend = true) {
            return add_scientific(data, style, std::move(name), legend);
        }
        SeriesHandle add_stem(const tc_plot_stem_data2d& data,
                                 tc_plot_stem_style2d style = tc_plot_stem_default_style2d(),
                                 std::string name = {}, bool legend = true) {
            return add_scientific(data, style, std::move(name), legend);
        }
        SeriesHandle add_errorbar(const tc_plot_errorbar_data2d& data,
                                 tc_plot_errorbar_style2d style = tc_plot_errorbar_default_style2d(),
                                 std::string name = {}, bool legend = true) {
            return add_scientific(data, style, std::move(name), legend);
        }
        SeriesHandle add_cross_sections(const tc_plot_cross_sections_data2d& data,
                                 tc_plot_cross_sections_style2d style = tc_plot_cross_sections_default_style2d(),
                                 std::string name = {}, bool legend = true) {
            return add_scientific(data, style, std::move(name), legend);
        }
        SeriesHandle add_contour(const tc_plot_contour_data2d& data,
                                 tc_plot_contour_style2d style = tc_plot_contour_default_style2d(),
                                 std::string name = {}, bool legend = true) {
            return add_scientific(data, style, std::move(name), legend);
        }

        const ScientificSeriesItem2D& scientific(SeriesHandle handle) const;
        void set_scientific_data(SeriesHandle handle, const ScientificData2D& data);
        void set_scientific_style(SeriesHandle handle, const ScientificStyle2D& style);
        void set_profile(SeriesHandle handle, std::size_t index, const char* name,
                         const tc_plot_profile_style2d* style);
        bool scientific_visible(SeriesHandle handle) const;
        void set_scientific_visible(SeriesHandle handle, bool visible);
        void remove_scientific(SeriesHandle handle);
        void clear_scientific();
        void set_polar_axes(const tc_plot_polar_axes2d& axes);
        tc_plot_polar_axes2d polar_axes() const;

        PlotAnnotationHandle create_data_marker(double x,
                                                double y,
                                                std::string text,
                                                std::size_t snap_line_index);

        tc_ui_size measure(tc_ui_document_handle document, tc_ui_constraints constraints) override;
        void layout(tc_ui_document_handle document, tc_ui_rect rect) override;
        void paint(tc_ui_document_handle document, tc_ui_paint_context* context) override;
        tc_ui_event_result pointer_event(tc_ui_document_handle document, const tc_ui_pointer_event* event) override;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;

        void update_chart_layout();
        void refresh_series();
        void paint_legend(tc_ui_document_handle document, tc_ui_paint_context* context, tc_ui_rect area);
        void update_auto_range();
        void invalidate_chart();
    };

} // namespace tcplot::gui_native

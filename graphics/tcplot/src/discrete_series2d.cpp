#include "discrete_series2d.hpp"

#include <array>
#include <numeric>

namespace tcplot::detail {

    HistogramSeries::HistogramSeries(tc_plot_histogram_data2d data) {
        if (data.normalization > TC_PLOT_HISTOGRAM_DENSITY || data.use_range > 1)
            throw std::invalid_argument("invalid histogram normalization or range flag");
        const auto mode = static_cast<HistogramNormalization>(data.normalization);
        const auto edges = checked_plot_span(data.edges.data, data.edges.count);
        Histogram result;
        if (data.counts || data.count) {
            if (data.samples.count || data.use_range)
                throw std::invalid_argument("precomputed counts require only edges and counts");
            result = histogram_from_counts(edges, checked_plot_span(data.counts, data.count), mode);
        } else {
            HistogramOptions options{data.bins, std::nullopt, edges, mode};
            if (data.use_range)
                options.range = HistogramRange{data.min, data.max};
            result = histogram(checked_plot_span(data.samples.data, data.samples.count), options);
        }
        bins.reserve(result.counts.size());
        include(bounds, result.edges.front(), 0);
        for (std::size_t i = 0; i < result.counts.size(); ++i) {
            bins.push_back({result.edges[i], result.edges[i + 1], result.heights[i], result.counts[i]});
            include(bounds, result.edges[i + 1], result.heights[i]);
        }
    }

    void HistogramSeries::set_style(Style value) {
        check_style({value.fill, value.outline}, {value.width_px});
        style = value;
    }

    bool HistogramSeries::paint(Paint& context, const PlotFrame2D& frame, const PolarScale2D&) const {
        const auto& range = frame.range();
        const tgfx::FillPaint fill{termin::srgb_to_linear(srgb(style.fill))};
        const tgfx::StrokePaint outline{termin::srgb_to_linear(srgb(style.outline)), style.width_px * frame.pixel_scale()};
        for (const auto& bin : bins) {
            if (bin.height == 0 || bin.right < range.x_min() || bin.left > range.x_max() ||
                bin.height < range.y_min() || range.y_max() < 0)
                continue;
            const auto a = frame.data_to_pixel(bin.left, bin.height);
            const auto b = frame.data_to_pixel(bin.right, 0);
            if (a.x >= b.x || a.y >= b.y)
                continue;
            if (style.fill.a > 0 && !context.rect({a.x, a.y, b.x - a.x, b.y - a.y}, fill))
                return false;
            if (style.width_px > 0 && style.outline.a > 0) {
                const termin::Vec2f corners[] = {{a.x, a.y}, {b.x, a.y}, {b.x, b.y}, {a.x, b.y}};
                if (!context.polyline(corners, outline, true))
                    return false;
            }
        }
        return true;
    }

    void HistogramSeries::nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D&) const {
        if (bins.empty())
            return;
        // Compare projected edges: a pixel obtained by projecting an internal
        // bin boundary belongs to its right bin even after float rounding.
        const auto it = std::upper_bound(bins.begin(), bins.end() - 1, pick.x,
            [&](float x, const tc_plot_histogram_bin2d& bin) { return x < frame.data_to_pixel(bin.right, 0).x; });
        const auto a = frame.data_to_pixel(it->left, it->height);
        const auto b = frame.data_to_pixel(it->right, 0);
        const auto index = static_cast<std::size_t>(it - bins.begin());
        Hit hit = sample_hit(index, std::midpoint(it->left, it->right), it->height);
        hit.x_min = it->left;
        hit.x_max = it->right;
        hit.y_min = 0;
        hit.count = it->count;
        pick.point(hit, {std::clamp(pick.x, a.x, b.x), std::clamp(pick.y, a.y, b.y)});
    }

    Measurements::Measurements(PlotProjection2D proj, tc_plot_xy2d xy)
        : Samples(xy), projection(proj),
          markers(std::make_unique<PlotScatterSeriesItem2D>(proj, x, y, PlotScatterSeriesStyle2D{})),
          bars(proj) {}

    bool Measurements::draw_markers(Paint& context, float dpi, tc_plot_color2d color, float diameter) const {
        return !diameter || (markers->set_style({srgb(color), diameter * dpi}) && markers->paint(context));
    }

    StemSeries::StemSeries(PlotProjection2D proj, tc_plot_stem_data2d data) : Measurements(proj, data) {
        style.baseline = std::numeric_limits<double>::quiet_NaN();
    }

    void StemSeries::set_style(Style value) {
        check_style({value.color, value.marker_color, value.baseline_color},
                    {value.width_px, value.marker_px, value.baseline_width_px});
        if (!std::isfinite(value.baseline))
            throw std::invalid_argument("stem baseline must be finite");
        if (value.baseline != style.baseline) {
            std::optional<PlotRange2D> next;
            std::vector<PlotSegment2D> stems;
            stems.reserve(x.size());
            for (std::size_t i = 0; i < x.size(); ++i) {
                stems.push_back({x[i], value.baseline, x[i], y[i]});
                include(next, x[i], y[i]);
            }
            if (!x.empty())
                include(next, x.front(), value.baseline);
            upload_segments(bars, stems);
            bounds = next;
        }
        style = value;
    }

    bool StemSeries::paint(Paint& context, const PlotFrame2D& frame, const PolarScale2D&) {
        if (x.empty())
            return true;
        if (style.baseline_width_px && frame.range().y_min() <= style.baseline &&
            style.baseline <= frame.range().y_max()) {
            const auto& area = frame.plot_area();
            const auto y0 = frame.data_to_pixel(x.front(), style.baseline).y;
            const termin::Vec2f line[] = {{area.x(), y0}, {area.right(), y0}};
            if (!context.polyline(line, tgfx::StrokePaint{termin::srgb_to_linear(srgb(style.baseline_color)),
                                                         style.baseline_width_px * frame.pixel_scale()}))
                return false;
        }
        return draw_segments(context, bars, style.color, style.width_px) &&
               draw_markers(context, frame.pixel_scale(), style.marker_color, style.marker_px);
    }

    void StemSeries::nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D&) const {
        for (std::size_t i = 0; i < x.size(); ++i) {
            const auto p = frame.data_to_pixel(x[i], y[i]);
            const auto hit = sample_hit(i, x[i], y[i]);
            if (style.width_px && y[i] != style.baseline)
                pick.segment(hit, p, frame.data_to_pixel(x[i], style.baseline));
            else if (style.marker_px)
                pick.point(hit, p);
        }
    }

    namespace {
        struct ErrorAxis {
            std::span<const double> lower, upper;

            ErrorAxis(tc_plot_values minus, tc_plot_values plus, std::size_t n)
                : lower(checked_plot_span(minus.data, minus.count)),
                  upper(plus.count ? checked_plot_span(plus.data, plus.count) : lower) {
                if (lower.empty() && !upper.empty())
                    throw std::invalid_argument("an upper error requires a lower error");
                for (auto values : {lower, upper}) {
                    if (!values.empty() && values.size() != 1 && values.size() != n)
                        throw std::invalid_argument("errors must be scalar or match the number of measurements");
                    for (double v : values)
                        if (v < 0 || !std::isfinite(v))
                            throw std::invalid_argument("measurement errors must be finite and nonnegative");
                }
            }

            std::pair<double, double> endpoints(double center, std::size_t i) const {
                if (lower.empty())
                    return {center, center};
                const double a = center - lower[lower.size() == 1 ? 0 : i];
                const double b = center + upper[upper.size() == 1 ? 0 : i];
                if (!std::isfinite(a) || !std::isfinite(b))
                    throw std::invalid_argument("measurement interval overflow");
                return {a, b};
            }
        };
    } // namespace

    ErrorbarSeries::ErrorbarSeries(PlotProjection2D proj, tc_plot_errorbar_data2d data)
        : Measurements(proj, data.samples), horizontal(data.x_minus.count != 0),
          vertical(data.y_minus.count != 0), caps(proj) {
        const ErrorAxis dx(data.x_minus, data.x_plus, x.size());
        const ErrorAxis dy(data.y_minus, data.y_plus, y.size());
        if (!horizontal && !vertical && !x.empty())
            throw std::invalid_argument("provide errors along X, Y, or both axes");
        std::vector<PlotSegment2D> whiskers;
        intervals.reserve(x.size());
        for (std::size_t i = 0; i < x.size(); ++i) {
            const auto [left, right] = dx.endpoints(x[i], i);
            const auto [bottom, top] = dy.endpoints(y[i], i);
            if (horizontal)
                whiskers.push_back({left, y[i], right, y[i]});
            if (vertical)
                whiskers.push_back({x[i], bottom, x[i], top});
            intervals.push_back({left, right, bottom, top});
            include(bounds, left, bottom);
            include(bounds, right, top);
        }
        upload_segments(bars, whiskers);
    }

    void ErrorbarSeries::set_style(Style value) {
        check_style({value.color, value.marker_color, value.line_color},
                    {value.width_px, value.marker_px, value.cap_px, value.line_width_px});
        if (value.line_width_px && !connection)
            connection = std::make_unique<PlotLineSeriesItem2D>(
                projection, x, y, std::vector<double>{}, PlotLineSeriesStyle2D{});
        if (value.cap_px != style.cap_px && value.cap_px > 0) {
            const float half = value.cap_px / 2;
            std::vector<PlotSegment2D> ends;
            for (std::size_t i = 0; i < x.size(); ++i) {
                const auto& b = intervals[i];
                if (horizontal)
                    for (double a : {b.x_min, b.x_max})
                        ends.push_back({a, y[i], a, y[i], 0, -half, 0, half});
                if (vertical)
                    for (double a : {b.y_min, b.y_max})
                        ends.push_back({x[i], a, x[i], a, -half, 0, half, 0});
            }
            upload_segments(caps, ends);
        }
        style = value;
    }

    bool ErrorbarSeries::paint(Paint& context, const PlotFrame2D& frame, const PolarScale2D&) {
        const float dpi = frame.pixel_scale();
        if (style.line_width_px && (!connection->set_style({srgb(style.line_color), style.line_width_px * dpi}) ||
                                    !connection->paint(context)))
            return false;
        return draw_segments(context, bars, style.color, style.width_px) &&
               (!style.cap_px || draw_segments(context, caps, style.color, style.width_px)) &&
               draw_markers(context, dpi, style.marker_color, style.marker_px);
    }

    void ErrorbarSeries::nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D&) const {
        for (std::size_t i = 0; i < x.size(); ++i) {
            const auto& r = intervals[i];
            const Hit hit{i, 0, x[i], y[i], r.x_min, r.x_max, r.y_min, r.y_max, 0, 0, 0};
            if (style.marker_px || style.line_width_px)
                pick.point(hit, frame.data_to_pixel(x[i], y[i]));
            if (!style.width_px)
                continue;
            const auto whisker = [&](PlotPixelPoint2D a, PlotPixelPoint2D b, float dx, float dy) {
                pick.segment(hit, a, b);
                if (style.cap_px)
                    for (auto p : {a, b})
                        pick.segment(hit, {p.x - dx, p.y - dy}, {p.x + dx, p.y + dy});
            };
            const float cap = style.cap_px * frame.pixel_scale() / 2;
            if (horizontal)
                whisker(frame.data_to_pixel(r.x_min, y[i]), frame.data_to_pixel(r.x_max, y[i]), 0, cap);
            if (vertical)
                whisker(frame.data_to_pixel(x[i], r.y_min), frame.data_to_pixel(x[i], r.y_max), cap, 0);
        }
    }

} // namespace tcplot::detail

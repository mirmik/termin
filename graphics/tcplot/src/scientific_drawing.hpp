#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "tcplot/plot_segments2d.hpp"
#include "tcplot/scientific_series2d.hpp"
#include "tcplot/scientific_views.hpp"

namespace tcplot::detail {

    using Paint = termin::visual::GraphicItemPaintContext2D;
    using Hit = tc_plot_scientific_hit2d;

    inline SrgbColor srgb(tc_plot_color2d c) {
        return {c.r, c.g, c.b, c.a};
    }

    inline tc_plot_color2d from_srgb(SrgbColor c) {
        return {c.r, c.g, c.b, c.a};
    }

    inline void check_style(std::initializer_list<tc_plot_color2d> colors, std::initializer_list<float> sizes) {
        for (auto c : colors) {
            if (!std::isfinite(c.r) || !std::isfinite(c.g) || !std::isfinite(c.b) || !std::isfinite(c.a))
                throw std::invalid_argument("series colors must be finite");
        }
        for (float v : sizes)
            if (!std::isfinite(v) || v < 0)
                throw std::invalid_argument("series widths and sizes must be finite and nonnegative");
    }

    inline void include(std::optional<PlotRange2D>& range, double x, double y) {
        if (!range) {
            range = PlotRange2D{x, x, y, y};
            return;
        }
        range = PlotRange2D{std::min(range->x_min(), x), std::max(range->x_max(), x),
                            std::min(range->y_min(), y), std::max(range->y_max(), y)};
    }

    struct Samples {
        std::vector<double> x, y;
        std::optional<PlotRange2D> bounds;

        explicit Samples(tc_plot_xy2d xy) {
            const auto xs = checked_plot_span(xy.x, xy.count);
            const auto ys = checked_plot_span(xy.y, xy.count);
            for (std::size_t i = 0; i < xy.count; ++i) {
                if (!std::isfinite(xs[i]) || !std::isfinite(ys[i]))
                    throw std::invalid_argument("series coordinates must be finite");
                include(bounds, xs[i], ys[i]);
            }
            x.assign(xs.begin(), xs.end());
            y.assign(ys.begin(), ys.end());
        }
    };

    // Distances are always measured in the displayed frame. A selected
    // whisker or stem returns the underlying sample rather than a synthetic
    // point interpolated along that segment.
    struct Pick {
        float x, y, tolerance;
        std::optional<Hit> best;

        void consider(Hit candidate, double distance) {
            if (distance <= tolerance && (!best || distance < best->distance_px)) {
                candidate.distance_px = static_cast<float>(distance);
                best = candidate;
            }
        }

        void point(Hit candidate, PlotPixelPoint2D p) {
            consider(candidate, std::hypot(p.x - x, p.y - y));
        }

        void segment(Hit candidate, PlotPixelPoint2D a, PlotPixelPoint2D b,
                     std::optional<PlotPoint2D> interpolate_to = std::nullopt) {
            const double dx = static_cast<double>(b.x) - a.x;
            const double dy = static_cast<double>(b.y) - a.y;
            const double length2 = dx * dx + dy * dy;
            const double t = length2 == 0 ? 0 : std::clamp(((x - a.x) * dx + (y - a.y) * dy) / length2, 0., 1.);
            if (interpolate_to) {
                candidate.x = candidate.x_min = candidate.x_max = std::lerp(candidate.x, interpolate_to->x, t);
                candidate.y = candidate.y_min = candidate.y_max = std::lerp(candidate.y, interpolate_to->y, t);
            }
            consider(candidate, std::hypot(a.x - x + t * dx, a.y - y + t * dy));
        }
    };

    inline Hit sample_hit(std::size_t index, double x, double y) {
        return {index, 0, x, y, x, x, y, y, 0.0, 0.f, 0};
    }

    inline bool draw_segments(Paint& paint, PlotSegments2D& batch, tc_plot_color2d color, float width) {
        return width == 0 || (batch.set_style(srgb(color), width) && batch.paint(paint));
    }

    inline void upload_segments(PlotSegments2D& batch, const std::vector<PlotSegment2D>& segments) {
        if (!batch.set_data(segments))
            throw std::runtime_error("failed to prepare independent plot segments");
    }

    struct PolarSeries : Samples {
        static constexpr auto kind = TC_CHART_SERIES_POLAR_2D;
        using Style = tc_plot_polar_style2d;
        Style style{};
        bool degrees;

        explicit PolarSeries(tc_plot_polar_data2d data);
        void set_style(Style value);
        std::optional<tgfx::Path2f> clip(const PlotFrame2D& frame, const PolarScale2D& scale) const;
        bool paint(Paint& paint, const PlotFrame2D& frame, const PolarScale2D& scale) const;
        void nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D& scale) const;
        tc_plot_color2d color() const { return style.width_px ? style.color : style.marker_color; }
    };

} // namespace tcplot::detail

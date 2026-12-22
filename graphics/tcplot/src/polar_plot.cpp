#include "scientific_drawing.hpp"
#include "tcplot/plot_layout2d.hpp"

#include <tcbase/tc_log.hpp>
#include <termin_visual_scene/tc_visual_scene_item2d.h>

#include <limits>
#include <numbers>

namespace tcplot {
    namespace {

        PolarProjection projection(const PlotFrame2D& frame, const PolarScale2D& scale, bool degrees = false) {
            const auto& area = frame.plot_area();
            const auto& range = frame.range();
            const float size = scale.font_size * frame.pixel_scale();
            const float pad = std::min({size * 2.25f, area.width() * .22f, area.height() * .22f});
            return PolarProjection(
                {area.x() + pad, area.y() + pad, area.width() - 2 * pad, area.height() - 2 * pad},
                {range.y_min(), range.y_max(), scale.zero_angle_rad, scale.clockwise,
                 degrees ? AngleUnit::Degrees : AngleUnit::Radians,
                 scale.labels_in_degrees ? AngleUnit::Degrees : AngleUnit::Radians});
        }

        // Clip the segment itself. Clamping its two radii independently would
        // change its slope and turn wholly invisible chords into visible ones.
        bool clip_chord(PlotPixelPoint2D& a, PlotPixelPoint2D& b, const PolarProjection& polar) {
            const auto center = polar.center();
            const double x = a.x - center.x, y = a.y - center.y;
            const double dx = static_cast<double>(b.x) - a.x, dy = static_cast<double>(b.y) - a.y;
            const double radius = polar.radius();
            const double len = std::hypot(dx, dy);
            if (len <= 0.00001)
                return false;
            const double ux = dx / len, uy = dy / len;
            const double normal = x * uy - y * ux;
            if (std::abs(normal) >= radius)
                return false;
            const double extent = std::sqrt((radius - normal) * (radius + normal));
            const double start = -(x * ux + y * uy);
            const double lo = std::max(0., start - extent), hi = std::min(len, start + extent);
            if (hi <= lo)
                return false;
            b = {static_cast<float>(a.x + ux * hi), static_cast<float>(a.y + uy * hi)};
            a = {static_cast<float>(a.x + ux * lo), static_cast<float>(a.y + uy * lo)};
            return true;
        }

    } // namespace

    void PolarScale2D::configure(const tc_plot_polar_axes2d& axes) {
        if (axes.clockwise > 1 || axes.labels_in_degrees > 1 || axes.angular_ticks == 0 ||
            axes.radial_ticks == 0 || axes.angular_ticks > 360 || axes.radial_ticks > 100)
            throw std::invalid_argument("polar axes require 1..360 angular and 1..100 radial divisions");
        if (!std::isfinite(axes.radial_max - axes.radial_min))
            throw std::invalid_argument("polar radial span must be finite");
        const PolarProjection check({0, 0, 1, 1}, {axes.radial_min, axes.radial_max, axes.zero_angle_rad});
        zero_angle_rad = check.options().zero_angle_rad;
        clockwise = axes.clockwise != 0;
        labels_in_degrees = axes.labels_in_degrees != 0;
        angular_ticks = axes.angular_ticks;
        radial_ticks = axes.radial_ticks;
    }

    PlotRange2D PolarScale2D::fit(std::optional<PlotRange2D> bounds, double padding) {
        const auto fitted = fit_optional_plot_range2d(bounds, padding);
        if (!fitted)
            throw std::invalid_argument("cannot fit polar scale to the data");
        const double min = !bounds || bounds->y_min() >= 0 ? 0 : fitted->y_min();
        return {0, 2 * std::numbers::pi, min, fitted->y_max()};
    }

    tc_plot_polar_axes2d PolarScale2D::snapshot(const PlotRange2D& range) const {
        return {range.y_min(), range.y_max(), zero_angle_rad, clockwise, labels_in_degrees, angular_ticks, radial_ticks};
    }

    std::optional<PlotRange2D> PolarScale2D::zoom(const PlotFrame2D& frame, float x, float y, float steps) const {
        if (!std::isfinite(steps) || steps == 0 || !projection(frame, *this).unproject(x, y))
            return std::nullopt;
        const auto& range = frame.range();
        const double max = range.y_min() + range.y_span() * std::pow(0.9, std::clamp(steps, -20.f, 20.f));
        if (!std::isfinite(max) || max <= range.y_min())
            return std::nullopt;
        return PlotRange2D{range.x_min(), range.x_max(), range.y_min(), max};
    }

    bool PolarScale2D::paint(detail::Paint& context, const PlotFrame2D& frame, SrgbColor color, float width) const {
        const auto polar = projection(frame, *this);
        const auto center = polar.center();
        const auto ticks = polar.ticks(angular_ticks, radial_ticks);
        const float radius = polar.radius();
        const float size = font_size * frame.pixel_scale();
        const tgfx::StrokePaint stroke{termin::srgb_to_linear(color), width * frame.pixel_scale()};
        const tgfx::FillPaint empty{termin::LinearColor{0, 0, 0, 0}};
        for (std::size_t i = 1; i <= radial_ticks; ++i) {
            const float r = radius * static_cast<float>(i) / radial_ticks;
            if (!context.ellipse({center.x - r, center.y - r, 2 * r, 2 * r}, empty, stroke))
                return false;
        }
        tgfx::Path2f rays;
        for (const auto& tick : ticks.angles) {
            if (!rays.move_to({center.x, center.y}) || !rays.line_to({tick.pixel.x, tick.pixel.y}))
                return false;
        }
        if (!context.path(std::move(rays), std::nullopt, stroke))
            return false;
        if (radius < size * 2)
            return true;
        const auto text = [&](const std::string& value, float x, float y) {
            return context.text(value, font_uri, {x, y}, size, foreground, tgfx::TextAnchor2D::Center,
                                std::nullopt, tgfx::TextVerticalAnchor2D::Center);
        };
        const float angular_spacing = 2 * std::numbers::pi_v<float> * radius / angular_ticks;
        const auto every = std::max(1u, static_cast<unsigned>(std::ceil(3.0f * size / angular_spacing)));
        for (std::size_t i = 0; i < ticks.angles.size(); i += every) {
            if (i > 0 && ticks.angles.size() - i < every)
                break;
            const auto& tick = ticks.angles[i];
            const float factor = 1 + 1.25f * size / radius;
            if (!text(tick.label, center.x + (tick.pixel.x - center.x) * factor,
                      center.y + (tick.pixel.y - center.y) * factor))
                return false;
        }
        return true;
    }

    namespace {
        class PolarLabels final : public termin::visual::NativeGraphicItem2D {
        public:
            PolarLabels(PlotProjection2D projection, std::shared_ptr<const PolarScale2D> scale)
                : NativeGraphicItem2D("tcplot.PolarLabels2D"), projection_(projection), scale_(std::move(scale)) {}

            std::optional<termin::Bounds2f> local_bounds() const override {
                const auto snapshot = projection_.snapshot();
                if (!snapshot)
                    return std::nullopt;
                const auto area = snapshot->frame.plot_area();
                return termin::Bounds2f{area.x(), area.y(), area.right(), area.bottom()};
            }

            bool hit_test(termin::Vec2f, float) const override { return false; }

            bool paint(detail::Paint& context) const override {
                const auto snapshot = projection_.snapshot();
                if (!snapshot) {
                    tc::Log::error("PolarLabels rejected stale projection");
                    return false;
                }
                const auto& frame = snapshot->frame;
                const auto polar = projection(frame, *scale_);
                const float size = scale_->font_size * frame.pixel_scale();
                const float r = polar.radius();
                if (r < size * 2)
                    return true;

                // Place labels between spokes. Keep the outside ring clear of
                // the angular scale, even when the zero direction is rotated.
                const auto ticks = polar.ticks(1, scale_->radial_ticks);
                const double angle = std::min(std::numbers::pi / 4, std::numbers::pi / scale_->angular_ticks);
                const tgfx::FillPaint background{termin::srgb_to_linear(scale_->background)};
                const auto center = polar.center();
                std::optional<termin::Rect2f> previous;
                for (std::size_t i = ticks.radii.size(); i > 0; --i) {
                    const auto& tick = ticks.radii[i - 1];
                    auto p = polar.project(angle, tick.value);
                    if (i == ticks.radii.size()) {
                        p.x -= size * (p.x - center.x) / r;
                        p.y -= size * (p.y - center.y) / r;
                    }
                    const float half = size * (.29f * tick.label.size() + .15f);
                    const termin::Rect2f box{p.x - half, p.y - size * .55f, 2 * half, size * 1.1f};
                    const float gap = size * .5f;
                    if (previous && box.x < previous->x + previous->width + gap &&
                        box.x + box.width + gap > previous->x && box.y < previous->y + previous->height + gap &&
                        box.y + box.height + gap > previous->y)
                        continue;
                    previous = box;
                    if (!context.rounded_rect(box, size * .2f, background) ||
                        !context.text(tick.label, scale_->font_uri, {p.x, p.y}, size, scale_->foreground,
                                      tgfx::TextAnchor2D::Center, std::nullopt, tgfx::TextVerticalAnchor2D::Center))
                        return false;
                }
                return true;
            }

        private:
            PlotProjection2D projection_;
            std::shared_ptr<const PolarScale2D> scale_;
        };
    } // namespace

    void update_polar_labels2d(termin::visual::TcVisualScene scene, PlotProjection2D projection,
                               std::shared_ptr<const PolarScale2D> scale, tc_graphic_item_handle& labels,
                               std::int64_t z_order, tc_graphic_item_handle parent) {
        if (!scale) {
            if (!tc_graphic_item_handle_is_invalid(labels) && !scene.destroy(labels))
                throw std::runtime_error("failed to remove polar labels");
            labels = tc_graphic_item_handle_invalid();
            return;
        }
        if (!tc_graphic_item_handle_is_invalid(labels))
            return;
        auto item = std::make_unique<PolarLabels>(projection, std::move(scale));
        item->set_z_order(z_order);
        const auto handle = scene.adopt(std::move(item));
        if (!handle)
            throw std::runtime_error("failed to create polar labels");
        if (!tc_graphic_item_handle_is_invalid(parent) &&
            !tc_visual_scene_item_set_parent(scene.handle(), *handle, parent,
                                             tc_visual_scene_item_child_count(scene.handle(), parent))) {
            scene.destroy(*handle);
            throw std::runtime_error("failed to attach polar labels");
        }
        labels = *handle;
    }

    namespace detail {

        PolarSeries::PolarSeries(tc_plot_polar_data2d data) : Samples(data.samples), degrees(data.degrees != 0) {
            if (data.degrees > 1)
                throw std::invalid_argument("invalid angular unit");
            if (bounds)
                bounds = PlotRange2D{0, 2 * std::numbers::pi, std::min(0., bounds->y_min()), bounds->y_max()};
        }

        void PolarSeries::set_style(Style value) {
            check_style({value.color, value.marker_color}, {value.width_px, value.marker_px});
            if (value.closed > 1)
                throw std::invalid_argument("invalid polar closure flag");
            style = value;
        }

        std::optional<tgfx::Path2f> PolarSeries::clip(const PlotFrame2D& frame, const PolarScale2D& scale) const {
            if (!bounds)
                return std::nullopt;
            const auto polar = projection(frame, scale, degrees);
            const auto c = polar.center();
            const float r = polar.radius();
            // Chord clipping limits the centreline. Clip the complete stroke
            // and markers as well when their footprint can reach the rim.
            const float half = std::max(style.marker_px, style.width_px) * frame.pixel_scale() / 2;
            const double clearance = (frame.range().y_max() - bounds->y_max()) / frame.range().y_span();
            if (!half || clearance * r > half)
                return std::nullopt;
            tgfx::Path2f mask;
            constexpr float k = .55228475f;
            if (!mask.move_to({c.x + r, c.y}) ||
                !mask.cubic_to({c.x + r, c.y + k*r}, {c.x + k*r, c.y + r}, {c.x, c.y + r}) ||
                !mask.cubic_to({c.x - k*r, c.y + r}, {c.x - r, c.y + k*r}, {c.x - r, c.y}) ||
                !mask.cubic_to({c.x - r, c.y - k*r}, {c.x - k*r, c.y - r}, {c.x, c.y - r}) ||
                !mask.cubic_to({c.x + k*r, c.y - r}, {c.x + r, c.y - k*r}, {c.x + r, c.y}) ||
                !mask.close())
                throw std::runtime_error("invalid circular clip geometry");
            return mask;
        }

        bool PolarSeries::paint(Paint& context, const PlotFrame2D& frame, const PolarScale2D& scale) const {
            if (x.empty())
                return true;
            const auto polar = projection(frame, scale, degrees);
            const float dpi = frame.pixel_scale();
            if (style.width_px > 0 && x.size() > 1) {
                tgfx::Path2f path;
                PlotPixelPoint2D previous = polar.project(x.front(), y.front());
                std::optional<PlotPixelPoint2D> tail;
                const auto n = x.size() + (style.closed && x.size() > 2 ? 1 : 0);
                for (std::size_t i = 1; i < n; ++i) {
                    const auto next = polar.project(x[i % x.size()], y[i % x.size()]);
                    auto a = previous, b = next;
                    previous = next;
                    if (!clip_chord(a, b, polar))
                        continue;
                    if ((!tail || tail->x != a.x || tail->y != a.y) && !path.move_to({a.x, a.y}))
                        return false;
                    if (!path.line_to({b.x, b.y}))
                        return false;
                    tail = b;
                }
                if (!path.empty() && !context.path(std::move(path), std::nullopt,
                        tgfx::StrokePaint{termin::srgb_to_linear(srgb(style.color)), style.width_px * dpi,
                                          tgfx::StrokeJoin::Round}))
                    return false;
            }
            if (style.marker_px > 0) {
                const float d = style.marker_px * dpi;
                const tgfx::FillPaint marker{termin::srgb_to_linear(srgb(style.marker_color))};
                for (std::size_t i = 0; i < x.size(); ++i) {
                    if (y[i] < frame.range().y_min() || y[i] > frame.range().y_max())
                        continue;
                    const auto p = polar.project(x[i], y[i]);
                    if (!context.ellipse({p.x - d/2, p.y - d/2, d, d}, marker))
                        return false;
                }
            }
            return true;
        }

        void PolarSeries::nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D& scale) const {
            const auto polar = projection(frame, scale, degrees);
            if ((!style.marker_px && (!style.width_px || x.size() < 2)) || !polar.unproject(pick.x, pick.y))
                return;
            for (std::size_t i = 0; i < x.size(); ++i)
                if (y[i] >= frame.range().y_min() && y[i] <= frame.range().y_max())
                    pick.point(sample_hit(i, x[i], y[i]), polar.project(x[i], y[i]));
        }

    } // namespace detail
} // namespace tcplot

#include "field_series2d.hpp"
#include "scientific_numeric.hpp"

#include <tcplot/axes.hpp>

#include <cstdio>
#include <deque>
#include <unordered_map>

namespace tcplot::detail {

    SectionSeries::SectionSeries(PlotProjection2D projection, tc_plot_cross_sections_data2d data) {
        const auto grid = grid_view(data.grid);
        const auto selection = profile_selection(data.selection);
        axis = selection.axis;
        const auto free_axis = axis == ProfileAxis::AlongX ? grid.x : grid.y;
        // A short explicit selection can expand into a very large field of
        // interpolated samples. Check the packed segment stream up front.
        const auto count = profile_count(grid, selection);
        if (count > UINT32_MAX / (8 * sizeof(float)) / free_axis.size())
            throw std::invalid_argument("cross-section geometry exceeds the plot upload range");
        auto profiles = extract_profiles(grid, selection);
        positions.assign(free_axis.begin(), free_axis.end());
        slices.reserve(profiles.size());
        std::vector<PlotSegment2D> segments;
        for (auto& profile : profiles) {
            segments.clear();
            std::optional<PlotRange2D> extent;
            std::vector<std::size_t> isolated;
            const auto& z = profile.values;
            for (std::size_t i = 0; i < positions.size(); ++i) {
                if (!std::isfinite(z[i]))
                    continue;
                include(extent, positions[i], z[i]);
                if (i && std::isfinite(z[i - 1]))
                    segments.push_back({positions[i - 1], z[i - 1], positions[i], z[i]});
                else if (i + 1 == positions.size() || !std::isfinite(z[i + 1]))
                    isolated.push_back(i);
            }
            PlotSegments2D curve(projection);
            upload_segments(curve, segments);
            auto color = styles::cycle_color(static_cast<std::uint32_t>(slices.size()));
            auto name = (axis == ProfileAxis::AlongX ? "y = " : "x = ") + axes::format_tick(profile.coordinate);
            slices.push_back({std::move(profile), std::move(curve), std::move(name), {from_srgb(color), 1}, extent,
                              std::move(isolated)});
        }
        fit_visible();
    }

    void SectionSeries::set_style(Style value) {
        check_style({}, {value.width_px});
        style = value;
    }

    void SectionSeries::set_profile(std::size_t index, const char* name, const tc_plot_profile_style2d* value) {
        auto& slice = slices.at(index);
        if (value) {
            check_style({value->color}, {});
            if (value->visible > 1)
                throw std::invalid_argument("profile visibility must be zero or one");
        }
        if (name)
            slice.name = name;
        if (value) {
            const bool changed = slice.style.visible != value->visible;
            slice.style = *value;
            if (changed)
                fit_visible();
        }
    }

    void SectionSeries::inherit_styles(const SectionSeries& previous) {
        if (previous.axis != axis)
            return;
        // The same slice may be requested twice. Match equal positions in
        // their original order, even after reordering the other slices.
        std::unordered_map<double, std::deque<const Slice*>> by_position;
        for (const auto& old : previous.slices)
            by_position[old.profile.coordinate].push_back(&old);
        for (auto& slice : slices) {
            auto it = by_position.find(slice.profile.coordinate);
            if (it == by_position.end() || it->second.empty())
                continue;
            const auto& old = *it->second.front();
            slice.style = old.style;
            slice.name = old.name;
            it->second.pop_front();
        }
        fit_visible();
    }

    void SectionSeries::fit_visible() {
        bounds.reset();
        for (const auto& slice : slices) {
            if (slice.style.visible && slice.bounds) {
                include(bounds, slice.bounds->x_min(), slice.bounds->y_min());
                include(bounds, slice.bounds->x_max(), slice.bounds->y_max());
            }
        }
    }

    tc_plot_color2d SectionSeries::color() const {
        for (const auto& s : slices)
            if (s.style.visible)
                return s.style.color;
        return {};
    }

    bool SectionSeries::paint(Paint& context, const PlotFrame2D& frame, const PolarScale2D&) {
        if (!style.width_px)
            return true;
        for (auto& s : slices) {
            if (!s.style.visible)
                continue;
            if (!draw_segments(context, s.curve, s.style.color, style.width_px))
                return false;
            const float size = style.width_px * frame.pixel_scale();
            const tgfx::FillPaint fill{termin::srgb_to_linear(srgb(s.style.color))};
            for (const auto i : s.isolated) {
                const auto p = frame.data_to_pixel(positions[i], s.profile.values[i]);
                if (!context.ellipse({p.x - size / 2, p.y - size / 2, size, size}, fill))
                    return false;
            }
        }
        return true;
    }

    void SectionSeries::nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D&) const {
        if (!style.width_px)
            return;
        for (std::size_t k = 0; k < slices.size(); ++k) {
            if (!slices[k].style.visible)
                continue;
            const auto& profile = slices[k].profile;
            for (std::size_t i = 0; i < positions.size(); ++i) {
                if (!std::isfinite(profile.values[i]))
                    continue;
                auto hit = sample_hit(i, positions[i], profile.values[i]);
                hit.part = k;
                hit.coordinate = profile.coordinate;
                pick.point(hit, frame.data_to_pixel(hit.x, hit.y));
            }
        }
    }

    namespace {
        template <class F>
        void each_edge(const ContourPath& path, F visit) {
            for (std::size_t i = 1; i < path.points.size(); ++i)
                visit(path.points[i - 1], path.points[i]);
            if (path.closed && path.points.size() > 2)
                visit(path.points.back(), path.points.front());
        }

        // Limit label anchors to the visible portion of a segment, including
        // long segments for which both endpoints are outside the current view.
        bool clip_interval(float a, float b, float min, float max, float& start, float& end) {
            if (a == b)
                return min <= a && a <= max;
            const float p = (min - a) / (b - a);
            const float q = (max - a) / (b - a);
            start = std::max(start, std::min(p, q));
            end = std::min(end, std::max(p, q));
            return start < end;
        }

        struct Label {
            PlotPixelPoint2D center;
            float half_width;
            std::string text;
        };

        void label_path(const PlotFrame2D& frame, const ContourPath& path, const std::string& text,
                        float size, std::vector<Label>& labels) {
            const float half = size * (.35f * text.size() + .3f);
            const auto& area = frame.plot_area();
            if (area.width() <= 2 * half || area.height() <= 2 * size)
                return;
            std::optional<PlotPixelPoint2D> anchor;
            float visible_length = 0;
            float longest = 0;
            each_edge(path, [&](PlotPoint2D from, PlotPoint2D to) {
                const auto a = frame.data_to_pixel(from.x, from.y);
                const auto b = frame.data_to_pixel(to.x, to.y);
                float t0 = 0, t1 = 1;
                if (!clip_interval(a.x, b.x, area.x() + half, area.right() - half, t0, t1) ||
                    !clip_interval(a.y, b.y, area.y() + size, area.bottom() - size, t0, t1))
                    return;
                const float length = (t1 - t0) * std::hypot(b.x - a.x, b.y - a.y);
                visible_length += length;
                if (length <= longest)
                    return;
                const float t = (t0 + t1) * .5f;
                const PlotPixelPoint2D p{std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t)};
                for (const auto& other : labels)
                    if (std::abs(p.x - other.center.x) < half + other.half_width + size &&
                        std::abs(p.y - other.center.y) < 1.8f * size)
                        return;
                longest = length;
                anchor = p;
            });
            if (anchor && visible_length >= 2 * half + size)
                labels.push_back({*anchor, half, text});
        }
    } // namespace

    ContourSeries::ContourSeries(PlotProjection2D projection, tc_plot_contour_data2d data) {
        const auto grid = grid_view(data.grid);
        contours = extract_contours(grid, checked_plot_span(data.levels.data, data.levels.count), data.level_count);
        bounds = PlotRange2D{grid.x.front(), grid.x.back(), grid.y.front(), grid.y.back()};
        curves.reserve(contours.size());
        levels.reserve(contours.size());
        std::vector<PlotSegment2D> segments;
        for (const auto& contour : contours) {
            levels.push_back(contour.level);
            segments.clear();
            for (const auto& path : contour.paths)
                each_edge(path, [&](PlotPoint2D a, PlotPoint2D b) { segments.push_back({a.x, a.y, b.x, b.y}); });
            curves.emplace_back(projection);
            upload_segments(curves.back(), segments);
        }
        if (!levels.empty()) {
            const auto [a, b] = std::minmax_element(levels.begin(), levels.end());
            low = *a;
            high = *b;
        }
    }

    void ContourSeries::set_style(Style value) {
        check_style({value.color}, {value.width_px});
        if (value.colormap > TC_PLOT_COLORMAP_SOLID_2D || value.labels > 1 ||
            value.precision < 1 || value.precision > 17)
            throw std::invalid_argument("invalid contour palette, labels or precision");
        style = value;
    }

    tc_plot_color2d ContourSeries::color(double t) const {
        return style.colormap == TC_PLOT_COLORMAP_SOLID_2D ? style.color :
            from_srgb(styles::colormap(static_cast<SurfaceColorMap>(style.colormap), static_cast<float>(t)));
    }

    bool ContourSeries::paint(Paint& context, const PlotFrame2D& frame, const PolarScale2D& scale) {
        const float size = scale.font_size * frame.pixel_scale();
        std::vector<Label> labels;
        for (std::size_t i = 0; i < levels.size(); ++i) {
            const auto shade = color(low == high ? .5 : axis_fraction(levels[i], low, high));
            if (!draw_segments(context, curves[i], shade, style.width_px))
                return false;
            if (style.labels) {
                char text[48];
                std::snprintf(text, sizeof(text), "%.*g", static_cast<int>(style.precision), levels[i]);
                for (const auto& path : contours[i].paths)
                    label_path(frame, path, text, size, labels);
            }
        }
        const tgfx::FillPaint background{termin::srgb_to_linear(scale.background)};
        for (const auto& label : labels) {
            const auto p = label.center;
            if (!context.rounded_rect({p.x - label.half_width, p.y - size * .65f,
                                       2 * label.half_width, size * 1.3f}, size * .25f, background) ||
                !context.text(label.text, scale.font_uri, {p.x, p.y}, size, scale.foreground,
                              tgfx::TextAnchor2D::Center, std::nullopt, tgfx::TextVerticalAnchor2D::Center))
                return false;
        }
        return true;
    }

    void ContourSeries::nearest(Pick& pick, const PlotFrame2D& frame, const PolarScale2D&) const {
        if (!style.width_px)
            return;
        for (std::size_t i = 0; i < contours.size(); ++i) {
            std::size_t index = 0;
            for (const auto& path : contours[i].paths) {
                each_edge(path, [&](PlotPoint2D a, PlotPoint2D b) {
                    auto hit = sample_hit(index++, a.x, a.y);
                    hit.part = i;
                    hit.coordinate = levels[i];
                    pick.segment(hit, frame.data_to_pixel(a.x, a.y), frame.data_to_pixel(b.x, b.y), b);
                });
            }
        }
    }

} // namespace tcplot::detail

#include "tcplot/scientific_data.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <utility>

#include "scientific_numeric.hpp"
#include "tcplot/axes.hpp"

namespace tcplot {
    namespace {

        constexpr double turn = 2.0 * std::numbers::pi;

        double period(AngleUnit unit) {
            switch (unit) {
            case AngleUnit::Radians:
                return turn;
            case AngleUnit::Degrees:
                return 360.0;
            }
            throw std::invalid_argument("invalid polar angle unit");
        }

        bool increasing(std::span<const double> values) {
            if (values.empty() || !std::isfinite(values.front()))
                return false;
            for (std::size_t i = 1; i < values.size(); ++i) {
                if (!std::isfinite(values[i]) || values[i] <= values[i - 1])
                    return false;
            }
            return true;
        }

        void validate_edges(std::span<const double> edges) {
            if (edges.size() < 2 || !increasing(edges))
                throw std::invalid_argument("histogram edges must be finite and strictly increasing");
        }

        HistogramRange auto_range(std::span<const double> samples) {
            double lo = std::numeric_limits<double>::infinity();
            double hi = -lo;
            for (double value : samples) {
                if (std::isnan(value))
                    continue;
                if (!std::isfinite(value))
                    throw std::invalid_argument("histogram samples cannot be infinite");
                lo = std::min(lo, value);
                hi = std::max(hi, value);
            }
            if (lo > hi)
                return {0.0, 1.0};
            if (lo == hi) {
                // Keep even large constants distinguishable from their edges.
                const double pad = std::max(0.5, std::abs(lo) * std::sqrt(std::numeric_limits<double>::epsilon()));
                if (std::isfinite(lo - pad))
                    lo -= pad;
                if (std::isfinite(hi + pad))
                    hi += pad;
            }
            return {lo, hi};
        }

        void normalize(Histogram& result, HistogramNormalization normalization) {
            result.heights.reserve(result.counts.size());
            for (std::size_t i = 0; i < result.counts.size(); ++i) {
                double height = static_cast<double>(result.counts[i]);
                switch (normalization) {
                case HistogramNormalization::Count:
                    break;
                case HistogramNormalization::Probability:
                case HistogramNormalization::Density:
                    if (result.total != 0)
                        height /= static_cast<double>(result.total);
                    if (normalization == HistogramNormalization::Density) {
                        const double lo = result.edges[i];
                        const double hi = result.edges[i + 1];
                        const double width = hi - lo;
                        if (std::isfinite(width))
                            height /= width;
                        else
                            height = 0.5 * (height / (0.5 * hi - 0.5 * lo));
                        if (!std::isfinite(height))
                            throw std::invalid_argument("histogram density exceeds the finite range");
                    }
                    break;
                default:
                    throw std::invalid_argument("invalid histogram normalization");
                }
                result.heights.push_back(height);
            }
        }

    } // namespace

    void validate_grid(GridView grid) {
        if (grid.x.empty() || grid.y.empty() ||
            grid.x.size() > std::numeric_limits<std::size_t>::max() / grid.y.size() ||
            grid.x.size() * grid.y.size() != grid.z.size())
            throw std::invalid_argument("grid needs nonempty axes and exactly x.size * y.size samples");
        if (!increasing(grid.x) || !increasing(grid.y))
            throw std::invalid_argument("grid axes must be finite and strictly increasing");
        for (double value : grid.z) {
            if (std::isinf(value))
                throw std::invalid_argument("grid samples cannot be infinite");
        }
    }

    std::size_t profile_count(GridView grid, ProfileSelection selection) {
        validate_grid(grid);
        if (selection.axis != ProfileAxis::AlongX && selection.axis != ProfileAxis::AlongY)
            throw std::invalid_argument("invalid profile axis");
        const bool along_x = selection.axis == ProfileAxis::AlongX;
        const auto fixed = along_x ? grid.y : grid.x;
        const auto samples = along_x ? grid.x : grid.y;
        const auto indices = selection.indices;
        const auto coordinates = selection.coordinates;
        if (selection.step == 0 || (!indices.empty() && !coordinates.empty()) ||
            (selection.step != 1 && (!indices.empty() || !coordinates.empty())))
            throw std::invalid_argument("profiles require a positive step or one explicit coordinate or index list");
        for (std::uint32_t index : indices) {
            if (index >= fixed.size())
                throw std::invalid_argument("profile index outside the grid");
        }
        for (double coordinate : coordinates) {
            if (!std::isfinite(coordinate) || coordinate < fixed.front() || coordinate > fixed.back())
                throw std::invalid_argument("profile coordinate outside the grid");
        }
        const std::size_t count = !coordinates.empty() ? coordinates.size()
                                  : !indices.empty()   ? indices.size()
                                                       : 1 + (fixed.size() - 1) / selection.step;
        if (count > std::vector<Profile>().max_size() || count > std::vector<double>().max_size() / samples.size())
            throw std::invalid_argument("profile array dimensions overflow");
        return count;
    }

    std::vector<Profile> extract_profiles(GridView grid, ProfileSelection selection) {
        const auto count = profile_count(grid, selection);
        const bool along_x = selection.axis == ProfileAxis::AlongX;
        const auto fixed = along_x ? grid.y : grid.x;
        const auto samples = along_x ? grid.x : grid.y;
        const auto indices = selection.indices;
        const auto coordinates = selection.coordinates;
        const auto sample = [&](std::size_t slice, std::size_t offset) {
            return grid.z[along_x ? slice * grid.x.size() + offset : offset * grid.x.size() + slice];
        };
        std::vector<Profile> result;
        result.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            std::size_t upper;
            double coordinate;
            if (!coordinates.empty()) {
                coordinate = coordinates[i];
                upper =
                    static_cast<std::size_t>(std::lower_bound(fixed.begin(), fixed.end(), coordinate) - fixed.begin());
            } else {
                upper = indices.empty() ? i * selection.step : indices[i];
                coordinate = fixed[upper];
            }
            auto& profile = result.emplace_back();
            profile.coordinate = coordinate;
            profile.values.reserve(samples.size());
            // Read exact slices directly. A missing neighbour must not mask
            // a known sample if the interpolation weight would be zero.
            if (coordinate == fixed[upper]) {
                for (std::size_t j = 0; j < samples.size(); ++j)
                    profile.values.push_back(sample(upper, j));
            } else {
                const double t = detail::axis_fraction(coordinate, fixed[upper - 1], fixed[upper]);
                for (std::size_t j = 0; j < samples.size(); ++j) {
                    const double a = sample(upper - 1, j);
                    const double b = sample(upper, j);
                    profile.values.push_back(std::isnan(a) || std::isnan(b) ? std::numeric_limits<double>::quiet_NaN()
                                                                            : std::lerp(a, b, t));
                }
            }
        }
        return result;
    }

    std::optional<std::size_t> Histogram::bin_at(double value) const {
        if (edges.size() < 2 || !std::isfinite(value) || value < edges.front() || value > edges.back())
            return std::nullopt;
        if (value == edges.back())
            return edges.size() - 2;
        return static_cast<std::size_t>(std::upper_bound(edges.begin(), edges.end(), value) - edges.begin() - 1);
    }

    Histogram histogram(std::span<const double> samples, HistogramOptions options) {
        Histogram result;
        if (!options.edges.empty()) {
            if (options.range)
                throw std::invalid_argument("histogram edges cannot be combined with a separate range");
            validate_edges(options.edges);
            result.edges.assign(options.edges.begin(), options.edges.end());
        } else {
            if (options.bins == 0 || options.bins >= result.edges.max_size() || options.bins > result.counts.max_size())
                throw std::invalid_argument("invalid histogram bin count");
            const auto range = options.range ? *options.range : auto_range(samples);
            if (!std::isfinite(range.min) || !std::isfinite(range.max) || range.max <= range.min)
                throw std::invalid_argument("histogram range must be finite and increasing");
            result.edges.reserve(options.bins + 1);
            for (std::size_t i = 0; i <= options.bins; ++i) {
                const double t = static_cast<double>(i) / static_cast<double>(options.bins);
                result.edges.push_back(std::lerp(range.min, range.max, t));
            }
            validate_edges(result.edges);
        }
        result.counts.resize(result.edges.size() - 1);
        for (double value : samples) {
            if (std::isinf(value))
                throw std::invalid_argument("histogram samples cannot be infinite");
            if (const auto index = result.bin_at(value)) {
                ++result.counts[*index];
                ++result.total;
            }
        }
        normalize(result, options.normalization);
        return result;
    }

    Histogram histogram_from_counts(std::span<const double> edges,
                                    std::span<const std::uint64_t> counts,
                                    HistogramNormalization normalization) {
        validate_edges(edges);
        if (counts.size() != edges.size() - 1)
            throw std::invalid_argument("histogram needs one count per interval");
        Histogram result;
        for (auto count : counts) {
            if (count > std::numeric_limits<std::uint64_t>::max() - result.total)
                throw std::invalid_argument("histogram total exceeds the count range");
            result.total += count;
        }
        result.edges.assign(edges.begin(), edges.end());
        result.counts.assign(counts.begin(), counts.end());
        normalize(result, normalization);
        return result;
    }

    PolarProjection::PolarProjection(PlotRect2D area, PolarOptions options)
        : center_{area.x() + 0.5f * area.width(), area.y() + 0.5f * area.height()},
          radius_(0.5f * std::min(area.width(), area.height())),
          options_(options) {
        if (!std::isfinite(area.x()) || !std::isfinite(area.y()) || !std::isfinite(area.right()) ||
            !std::isfinite(area.bottom()) || !(radius_ > 0.0f))
            throw std::invalid_argument("polar plot requires a finite area with positive extents");
        if (!std::isfinite(options.radial_min) || !std::isfinite(options.radial_max) ||
            options.radial_max <= options.radial_min || !std::isfinite(options.zero_angle_rad))
            throw std::invalid_argument("polar plot requires finite orientation and increasing radial limits");
        period(options.input_unit);
        period(options.label_unit);
        options_.zero_angle_rad = std::remainder(options.zero_angle_rad, turn);
    }

    PlotPixelPoint2D PolarProjection::project(double angle, double value) const {
        if (!std::isfinite(angle) || !std::isfinite(value))
            throw std::invalid_argument("polar coordinates must be finite");
        if (value <= options_.radial_min)
            return center_;
        const double scale = detail::axis_fraction(value, options_.radial_min, options_.radial_max);
        const double input_period = period(options_.input_unit);
        const double radians = std::remainder(angle, input_period) * (turn / input_period);
        const double theta = options_.zero_angle_rad + (options_.clockwise ? -radians : radians);
        const double x = center_.x + radius_ * scale * std::cos(theta);
        const double y = center_.y - radius_ * scale * std::sin(theta);
        if (!(std::abs(x) <= std::numeric_limits<float>::max() && std::abs(y) <= std::numeric_limits<float>::max()))
            throw std::invalid_argument("polar point exceeds the screen coordinate range");
        return {static_cast<float>(x), static_cast<float>(y)};
    }

    std::optional<PlotPoint2D> PolarProjection::unproject(float x, float y) const {
        if (!std::isfinite(x) || !std::isfinite(y))
            return std::nullopt;
        const double dx = static_cast<double>(x) - center_.x;
        const double dy = static_cast<double>(center_.y) - y;
        const double distance = std::hypot(dx, dy);
        const double tolerance =
            std::numeric_limits<float>::epsilon() * std::max({std::abs(center_.x), std::abs(center_.y), radius_});
        if (distance > radius_ + tolerance)
            return std::nullopt;
        if (distance == 0.0)
            return PlotPoint2D{0.0, options_.radial_min};
        double angle = std::remainder(std::atan2(dy, dx) - options_.zero_angle_rad, turn);
        if (options_.clockwise)
            angle = -angle;
        if (std::abs(angle) * distance <= tolerance)
            angle = 0.0;
        if (angle < 0.0)
            angle += turn;
        return PlotPoint2D{angle * (period(options_.input_unit) / turn),
                           std::lerp(options_.radial_min, options_.radial_max, std::min(1.0, distance / radius_))};
    }

    PolarTicks PolarProjection::ticks(std::size_t angular_count, std::size_t radial_count) const {
        PolarTicks result;
        if (angular_count == 0 || radial_count == 0 || angular_count > result.angles.max_size() ||
            radial_count > result.radii.max_size())
            throw std::invalid_argument("invalid polar tick count");
        result.angles.reserve(angular_count);
        result.radii.reserve(radial_count);
        for (std::size_t i = 0; i < angular_count; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(angular_count);
            const double angle = t * period(options_.input_unit);
            auto label = axes::format_tick(t * period(options_.label_unit));
            if (options_.label_unit == AngleUnit::Degrees)
                label += "\xc2\xb0";
            result.angles.push_back({angle, project(angle, options_.radial_max), std::move(label)});
        }
        for (std::size_t i = 1; i <= radial_count; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(radial_count);
            const double value = std::lerp(options_.radial_min, options_.radial_max, t);
            const double spacing = (options_.radial_max - options_.radial_min) / static_cast<double>(radial_count);
            result.radii.push_back({value, project(0.0, value), axes::format_tick(value, spacing)});
        }
        return result;
    }

} // namespace tcplot

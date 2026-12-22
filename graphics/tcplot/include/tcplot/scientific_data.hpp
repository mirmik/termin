// CPU calculations shared by scientific plots. Input spans are borrowed only
// for the duration of a call. Invalid inputs throw std::invalid_argument with
// a diagnostic suitable for the public API boundary.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "tcplot/plot_frame2d.hpp"

namespace tcplot {

    // Sample locations, not outer cell boundaries. Both axes must be strictly
    // increasing. z[row * x.size() + column] can be NaN for a missing sample.
    struct GridView {
        std::span<const double> x, y, z;
    };

    TCPLOT_API void validate_grid(GridView grid);

    enum class ProfileAxis {
        AlongX,
        AlongY
    };

    // AlongX selects rows (fixed Y). AlongY selects columns (fixed X).
    // Empty lists select every step-th profile, starting at index zero.
    // An explicit list requires step = 1 and preserves order and duplicates.
    struct ProfileSelection {
        ProfileAxis axis = ProfileAxis::AlongX;
        std::size_t step = 1;
        std::span<const std::uint32_t> indices{};
        std::span<const double> coordinates{};
    };

    struct Profile {
        double coordinate = 0.0;
        // Same length as the free axis. A NaN breaks the polyline.
        std::vector<double> values;
    };

    // At an axis node return the exact slice. Between nodes use linear
    // interpolation, propagating missing endpoints. No extrapolation.
    // Validate the request and determine its output size before allocating
    // profiles or backend-specific vertex streams.
    TCPLOT_API std::size_t profile_count(GridView grid, ProfileSelection selection = {});
    TCPLOT_API std::vector<Profile> extract_profiles(GridView grid, ProfileSelection selection = {});

    struct ContourPath {
        // Closed paths omit the repeated endpoint.
        std::vector<PlotPoint2D> points;
        bool closed = false;
    };

    struct ContourLevel {
        double level = 0.0;
        std::vector<ContourPath> paths;
    };

    // An empty level list requests 'count' levels strictly between the finite
    // minimum and maximum. Constant or entirely missing fields have no such
    // levels. Explicit levels preserve input order, including empty results.
    // A missing corner suppresses its cell. Flat cells contribute no internal
    // edges. Whole edges at a level are emitted once if at least one incident
    // cell is nonconstant. Isolated vertices are omitted. At exact junctions
    // paths terminate rather than choosing an arbitrary continuation. An exact
    // bilinear saddle yields two crossing straight segments.
    TCPLOT_API std::vector<ContourLevel>
    extract_contours(GridView grid, std::span<const double> levels = {}, std::size_t count = 10);

    enum class HistogramNormalization {
        Count,
        Probability,
        Density
    };

    struct HistogramRange {
        double min = 0.0;
        double max = 1.0;
    };

    struct HistogramOptions {
        std::size_t bins = 10;
        std::optional<HistogramRange> range;
        // Non-empty edges supersede bins and cannot be combined with range.
        std::span<const double> edges{};
        HistogramNormalization normalization = HistogramNormalization::Count;
    };

    struct Histogram {
        std::vector<double> edges;
        std::vector<std::uint64_t> counts;
        std::vector<double> heights;
        std::uint64_t total = 0;

        // Bins include their left edge. Only the last includes its right edge.
        TCPLOT_API std::optional<std::size_t> bin_at(double value) const;
    };

    // NaN samples and out-of-range observations are omitted. An empty sample
    // defaults to [0,1]. Constant input gets a half-unit margin (more for
    // large magnitudes). Zero accepted observations give all-zero heights.
    TCPLOT_API Histogram histogram(std::span<const double> samples, HistogramOptions options = {});
    TCPLOT_API Histogram histogram_from_counts(std::span<const double> edges,
                                               std::span<const std::uint64_t> counts,
                                               HistogramNormalization normalization = HistogramNormalization::Count);

    enum class AngleUnit {
        Radians,
        Degrees
    };

    struct PolarOptions {
        double radial_min = 0.0;
        double radial_max = 1.0;
        // Offset from +X towards +Y, always radians regardless of axis labels.
        double zero_angle_rad = 0.0;
        bool clockwise = false;
        AngleUnit input_unit = AngleUnit::Radians;
        AngleUnit label_unit = AngleUnit::Degrees;
    };

    struct PolarTick {
        double value = 0.0;
        PlotPixelPoint2D pixel;
        std::string label;
    };

    struct PolarTicks {
        std::vector<PolarTick> angles;
        std::vector<PolarTick> radii;
    };

    class TCPLOT_API PolarProjection {
    public:
        explicit PolarProjection(PlotRect2D area, PolarOptions options = {});

        PlotPixelPoint2D center() const {
            return center_;
        }
        float radius() const {
            return radius_;
        }
        const PolarOptions& options() const {
            return options_;
        }
        // Below-minimum values land at the centre, never across it. Above the
        // maximum the projected point is outside the disk for line clipping.
        PlotPixelPoint2D project(double angle, double value) const;
        // Returns (angle in input units, radial value). At the centre the
        // angle is conventionally zero. Outside the disk returns nullopt.
        std::optional<PlotPoint2D> unproject(float x, float y) const;
        // Ray endpoints on the circumference and ring labels along the zero
        // ray. Angle tick values are expressed in input units.
        PolarTicks ticks(std::size_t angular_count = 12, std::size_t radial_count = 4) const;

    private:
        PlotPixelPoint2D center_;
        float radius_;
        PolarOptions options_;
    };

} // namespace tcplot

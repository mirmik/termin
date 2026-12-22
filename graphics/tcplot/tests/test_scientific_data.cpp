#include "tcplot/scientific_data.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {

    using namespace tcplot;
    constexpr double nan_value = std::numeric_limits<double>::quiet_NaN();
    constexpr double infinity = std::numeric_limits<double>::infinity();
    constexpr double largest = std::numeric_limits<double>::max();
    constexpr double pi = std::numbers::pi;

    void require(bool condition, const char* message) {
        if (!condition)
            throw std::runtime_error(message);
    }

    template <class F> void rejects(F operation, const char* message) {
        try {
            operation();
        } catch (const std::invalid_argument& error) {
            require(error.what()[0] != '\0', "input rejection should have a diagnostic");
            return;
        }
        throw std::runtime_error(message);
    }

    bool near(double a, double b, double tolerance = 1e-10) {
        return std::abs(a - b) <= tolerance;
    }

    void polar_projection() {
        constexpr std::array<PlotRect2D, 2> layouts{{{30, 45, 800, 400}, {10, 5, 400, 800}}};
        for (auto area : layouts) {
            const PolarProjection polar(area);
            const auto center = polar.center();
            require(center.x == area.x() + area.width() / 2 && center.y == area.y() + area.height() / 2,
                    "polar centre must include the viewport offset");
            require(polar.radius() == 200, "polar radius must fit both dimensions");
            for (double angle : {0.0, pi / 2, pi, 1.5 * pi}) {
                const auto point = polar.project(angle, 1);
                require(near(std::hypot(point.x - center.x, point.y - center.y), 200), "polar scale must be isotropic");
            }
            const auto quarter = polar.project(pi / 2, 0.5);
            require(quarter.x == center.x && quarter.y == center.y - 100, "positive angle should go upwards");
            const auto zero = polar.unproject(center.x, center.y);
            require(zero && zero->x == 0.0 && zero->y == 0.0, "polar centre should return the lower limit");
            const auto above = polar.project(0.0, 1.5);
            require(above.x == center.x + 300 && !polar.unproject(above.x, above.y),
                    "projection should leave outside points available for clipping");
            const auto below = polar.project(pi, -0.5);
            require(below.x == center.x && below.y == center.y, "below-min values cannot flip over the centre");
        }

        const PlotRect2D area{0, 0, 800, 400};
        const PolarProjection degrees(area, {-60, 0, pi / 2, true, AngleUnit::Degrees, AngleUnit::Radians});
        const PolarProjection radians(area, {-60, 0, pi / 2, true});
        const auto up = degrees.project(0, 0);
        const auto right = degrees.project(90, -30);
        const auto equivalent = radians.project(pi / 2, -30);
        require(up.x == 400 && up.y == 0, "zero direction should be configurable");
        require(right.x == 500 && right.y == 200, "clockwise dB axis should map 90 degrees correctly");
        require(right.x == equivalent.x && right.y == equivalent.y, "degrees and radians disagree");
        const auto center = degrees.unproject(400, 200);
        require(center && center->y == -60, "dB minimum must be at the centre");
        for (double angle : {-720.0, -5.0, 0.0, 7.0, 89.0, 180.0, 355.0, 360.0, 361.0}) {
            for (double value : {-55.0, -30.0, -9.0, 0.0}) {
                const auto point = degrees.project(angle, value);
                const auto recovered = degrees.unproject(point.x, point.y);
                require(recovered && recovered->x >= 0.0 && recovered->x < 360.0, "polar inverse turn out of range");
                require(near(std::remainder(recovered->x - angle, 360.0), 0.0, 0.0001) &&
                            near(recovered->y, value, 0.0001),
                        "polar inverse must recover input angle and radius across the seam");
            }
        }
        const auto ticks = degrees.ticks(8, 3);
        require(ticks.angles.size() == 8 && ticks.angles.back().value == 315 && ticks.angles[2].label == "1.5708",
                "polar labels should use independent units and avoid a duplicate full turn");
        require(ticks.radii.size() == 3 && near(ticks.radii.front().value, -40) && ticks.radii.back().value == 0,
                "polar ring values should follow the dB scale");
        require(radians.ticks(4).angles[1].label == "90\xc2\xb0", "degree labels should carry units");
        rejects([&] { PolarProjection invalid(area, {1, 1}); }, "zero radial span accepted");
        rejects([&] { PolarProjection invalid(area, {0, 1, nan_value}); }, "invalid zero direction accepted");
        rejects([&] { PolarProjection invalid({0, 0, 10, 0}); }, "zero-height polar viewport accepted");
        rejects([&] { degrees.project(infinity, 0); }, "infinite angle accepted");
        rejects([&] { degrees.ticks(0); }, "zero angular ticks accepted");
    }

    void histograms() {
        const double samples[]{-1, 0, 0.5, 1, 2, 3, 4, nan_value};
        const double edges[]{0, 1, 3};
        HistogramOptions options;
        options.edges = edges;
        const auto counts = histogram(samples, options);
        require(counts.total == 5 && counts.counts == std::vector<std::uint64_t>{2, 3} &&
                    counts.heights == std::vector<double>{2, 3},
                "wrong counts across unequal histogram bins");
        require(!counts.bin_at(-1) && !counts.bin_at(4) && !counts.bin_at(nan_value) && counts.bin_at(0) == 0 &&
                    counts.bin_at(std::nextafter(1.0, 0.0)) == 0 && counts.bin_at(1) == 1 && counts.bin_at(3) == 1,
                "inconsistent histogram boundary ownership");
        options.normalization = HistogramNormalization::Probability;
        const auto probability = histogram(samples, options);
        require(probability.heights == std::vector<double>{0.4, 0.6}, "bin probabilities are incorrect");
        options.normalization = HistogramNormalization::Density;
        const auto density = histogram(samples, options);
        require(density.heights == std::vector<double>{0.4, 0.3} &&
                    near(density.heights[0] + 2 * density.heights[1], 1),
                "histogram density must account for unequal widths");
        const auto precounted = histogram_from_counts(edges, counts.counts, options.normalization);
        require(precounted.heights == density.heights && precounted.total == density.total,
                "precomputed counts should use the same normalization");
        const auto empty = histogram({});
        require(empty.edges.size() == 11 && empty.edges.front() == 0 && empty.edges.back() == 1 && empty.total == 0,
                "empty histogram should have a neutral domain");
        const double outside[]{-1, 4, nan_value};
        const auto no_accepted = histogram(outside, options);
        require(no_accepted.total == 0 && no_accepted.heights == std::vector<double>{0, 0},
                "density must stay finite when no observation is accepted");
        const double same[]{4, 4, 4};
        const auto constant = histogram(same);
        require(constant.total == 3 && constant.counts[*constant.bin_at(4)] == 3, "constant samples were lost");
        options = {};
        options.bins = 1;
        options.range = HistogramRange{0, 3};
        require(histogram(samples, options).counts.front() == 5, "single interval did not include both boundaries");
        options.bins = 3;
        const double sparse[]{0, 3};
        require(histogram(sparse, options).counts == std::vector<std::uint64_t>{1, 0, 1},
                "interior empty bin disappeared");
        options.edges = edges;
        rejects([&] { histogram(samples, options); }, "ambiguous edge/range combination accepted");
        options = {};
        options.bins = 0;
        rejects([&] { histogram(samples, options); }, "zero histogram bins accepted");
        options.bins = std::numeric_limits<std::size_t>::max();
        rejects([&] { histogram(samples, options); }, "overflowing histogram bins accepted");
        const double repeated[]{0, 1, 1};
        options.edges = repeated;
        rejects([&] { histogram(samples, options); }, "nonincreasing edges accepted");
        const double infinite[]{1, infinity};
        rejects([&] { histogram(infinite); }, "infinite observations accepted");
        const std::uint64_t high[]{std::numeric_limits<std::uint64_t>::max(), 1};
        rejects([&] { histogram_from_counts(edges, high); }, "overflowing histogram total accepted");
        rejects([&] { histogram_from_counts(edges, {}); }, "wrong number of interval counts accepted");
        const double extremes[]{-largest, largest};
        const std::uint64_t single[]{1};
        const auto huge = histogram_from_counts(extremes, single, HistogramNormalization::Density);
        require(huge.heights.front() > 0, "wide interval density was rounded to zero by intermediate overflow");
    }

    void profiles() {
        const double x[]{0, 1, 4};
        const double y[]{-1, 2};
        const double z[]{-3, -1, 5, 6, 8, 14}; // 2*x + 3*y
        const GridView grid{x, y, z};
        const auto rows = extract_profiles(grid);
        require(rows.size() == 2 && rows[0].coordinate == -1 && rows[1].coordinate == 2 &&
                    rows[0].values == std::vector<double>{-3, -1, 5} && rows[1].values == std::vector<double>{6, 8, 14},
                "incorrect row-major samples");
        const double positions[]{2, 0, -1, 0};
        const auto slices = extract_profiles(grid, {ProfileAxis::AlongX, 1, {}, positions});
        require(slices.size() == 4 && slices[0].values == rows[1].values && slices[2].values == rows[0].values &&
                    slices[1].coordinate == 0 && near(slices[1].values[0], 0) && near(slices[1].values[1], 2) &&
                    near(slices[1].values[2], 8) && slices[1].values == slices[3].values,
                "wrong interpolation, ordering or endpoint handling for row selection");
        const double between[]{2};
        const auto column = extract_profiles(grid, {ProfileAxis::AlongY, 1, {}, between});
        require(column.size() == 1 && column[0].coordinate == 2 && near(column[0].values[0], 1) &&
                    near(column[0].values[1], 10),
                "column interpolation should respect nonuniform X");
        const std::uint32_t indexes[]{2, 0, 2};
        const auto selected = extract_profiles(grid, {ProfileAxis::AlongY, 1, indexes});
        const auto stepped = extract_profiles(grid, {ProfileAxis::AlongY, 2});
        require(stepped.size() == 2 && stepped[0].values == selected[1].values &&
                    stepped[1].values == selected[0].values && selected[0].coordinate == 4 &&
                    selected[0].values == selected[2].values,
                "profile stepping and index selection disagree");
        const double gap[]{-3, nan_value, 5, 6, 8, 14};
        const auto split = extract_profiles({x, y, gap}, {ProfileAxis::AlongX, 1, {}, positions});
        require(split[0].values[1] == 8 && std::isnan(split[1].values[1]) && std::isnan(split[2].values[1]),
                "profiles must preserve exact samples and gaps");
        rejects([&] { extract_profiles({x, y, x}); }, "mismatched grid size accepted");
        rejects([&] { extract_profiles({y, y, {}}); }, "empty values accepted");
        rejects([&] { extract_profiles(grid, {ProfileAxis::AlongX, 0}); }, "zero profile step accepted");
        rejects([&] { extract_profiles(grid, {ProfileAxis::AlongX, 1, indexes}); }, "invalid row index accepted");
        rejects([&] { extract_profiles(grid, {ProfileAxis::AlongY, 1, {}, positions}); }, "extrapolation accepted");
        rejects([&] { extract_profiles(grid, {ProfileAxis::AlongY, 2, indexes}); },
                "ambiguous profile selection accepted");
        const double reversed[]{4, 1, 0};
        rejects([&] { validate_grid({reversed, y, z}); }, "descending grid accepted");
        const double bad[]{0, 1, 2, 3, infinity, 5};
        rejects([&] { validate_grid({x, y, bad}); }, "infinite grid value accepted");
    }

    bool contains(const ContourPath& path, double x, double y) {
        return std::any_of(path.points.begin(), path.points.end(), [&](PlotPoint2D point) {
            return near(point.x, x) && near(point.y, y);
        });
    }

    void contour_geometry() {
        const double x[]{0, 1, 4};
        const double y[]{-1, 2};
        const double z[]{-3, -1, 5, 6, 8, 14};
        const double heights[]{3, -10, 8};
        const auto levels = extract_contours({x, y, z}, heights);
        require(levels.size() == 3 && levels[0].level == 3 && levels[1].level == -10 && levels[1].paths.empty(),
                "requested contour levels must preserve order and empty results");
        require(levels[0].paths.size() == 1 && !levels[0].paths[0].closed && levels[0].paths[0].points.size() == 3,
                "adjacent cells did not stitch into one open line");
        const auto& plane = levels[0].paths[0];
        require(contains(plane, 0, 1) && contains(plane, 1, 1.0 / 3.0) && contains(plane, 3, -1),
                "plane isoline has incorrect coordinates");
        const auto automatic = extract_contours({x, y, z}, {}, 3);
        require(automatic.size() == 3 && automatic[0].level == 1.25 && automatic[1].level == 5.5 &&
                    automatic[2].level == 9.75,
                "automatic levels must be interior points of the finite range");

        const double axis[]{0, 1, 2};
        const double d[]{0, 1, 2, 1, 2, 3, 2, 3, 4};
        const double two[]{2};
        const auto diagonal = extract_contours({axis, axis, d}, two);
        require(diagonal[0].paths.size() == 1 && diagonal[0].paths[0].points.size() == 3 &&
                    contains(diagonal[0].paths[0], 1, 1),
                "a line through an exact vertex should remain connected");

        const double wide[]{0, 1, 2, 3, 4};
        const double hills[]{0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 0, 0, 0, 0, 0};
        const double one[]{1};
        const auto peaks = extract_contours({wide, axis, hills}, one);
        require(peaks[0].paths.size() == 2, "two peaks at one level must produce two components");
        const auto repeated = extract_contours({wide, axis, hills}, one);
        require(repeated[0].paths.size() == peaks[0].paths.size(), "repeated contour lost a component");
        std::array<bool, 2> visited{};
        for (std::size_t i = 0; i < peaks[0].paths.size(); ++i) {
            const auto& path = peaks[0].paths[i];
            require(path.closed && path.points.size() == 4, "diamond should close without repeating its first vertex");
            const std::size_t peak = contains(path, 0.5, 1) ? 0 : 1;
            require(!visited[peak], "two contour components encircle the same peak");
            visited[peak] = true;
            const double cx = peak == 0 ? 1 : 3;
            require(contains(path, cx - 0.5, 1) && contains(path, cx + 0.5, 1) && contains(path, cx, 1.5) &&
                        contains(path, cx, 0.5),
                    "peak isolation lost one of its crossings");
            const auto& again = repeated[0].paths[i];
            require(again.closed == path.closed && again.points.size() == path.points.size(),
                    "repeated contour changed its topology");
            for (std::size_t j = 0; j < path.points.size(); ++j)
                require(path.points[j].x == again.points[j].x && path.points[j].y == again.points[j].y,
                        "repeated contour changed vertex coordinates or traversal order");
        }

        const double gap[]{0, 1, 2, 0, 1, 2, 0, nan_value, 2, 0, 1, 2, 0, 1, 2};
        const double half[]{0.5};
        const auto paths = extract_contours({axis, wide, gap}, half);
        require(paths[0].paths.size() == 2, "contour must break on missing cells");
        for (const auto& path : paths[0].paths)
            require(!path.closed && path.points.size() == 2 && near(std::abs(path.points[1].y - path.points[0].y), 1),
                    "contour crosses a missing cell");
        rejects([&] { extract_contours({x, y, z}, {}, 0); }, "empty automatic contour request accepted");
        const double invalid[]{0, nan_value};
        rejects([&] { extract_contours({x, y, z}, invalid); }, "NaN contour level accepted");
    }

    void contour_degeneracies() {
        const double xy[]{0, 1};
        const double zero[]{0};
        const auto paths = [&](std::array<double, 4> corners) {
            return extract_contours({xy, xy, corners}, zero).front().paths;
        };
        const auto dominant = paths({2, -1, -1, 2});
        require(dominant.size() == 2 && std::any_of(dominant.begin(),
                                                    dominant.end(),
                                                    [](const auto& path) {
                                                        return contains(path, 2.0 / 3.0, 0) &&
                                                               contains(path, 1, 1.0 / 3.0);
                                                    }),
                "strong positive diagonal chose the wrong saddle branch");
        // The midpoint is positive, while the actual saddle is negative.
        const auto shifted = paths({10, -2, -2, 0.1});
        require(shifted.size() == 2 && std::any_of(shifted.begin(),
                                                   shifted.end(),
                                                   [](const auto& path) {
                                                       return contains(path, 5.0 / 6.0, 0) &&
                                                              contains(path, 0, 5.0 / 6.0);
                                                   }),
                "saddles require the bilinear decider, not a centre sample");
        for (double magnitude : {1e-260, 1.0, largest}) {
            const auto exact = paths({magnitude, -magnitude, -magnitude, magnitude});
            require(exact.size() == 2 &&
                        std::any_of(exact.begin(),
                                    exact.end(),
                                    [](const auto& path) { return contains(path, 0.5, 0) && contains(path, 0.5, 1); }),
                    "an exact bilinear saddle should have two crossing branches");
        }
        require(paths({0, 0, 0, 0}).empty(), "constant plateau must not produce internal grid lines");
        require(paths({0, 1, 1, 0}).empty(), "isolated level vertices must not create a diagonal");
        const auto junction = paths({0, 0, -1, 1});
        require(junction.size() == 3, "whole-edge contour with perpendicular branch must split at its junction");
        for (const auto& path : junction)
            require(path.points.size() == 2 && contains(path, 0.5, 0), "flat edge intersection was misplaced");
        const double axis[]{0, 1, 2};
        const double row[]{1, 1, 1, 0, 0, 0, 1, 1, 1};
        const auto shared = extract_contours({axis, axis, row}, zero);
        require(shared[0].paths.size() == 1 && shared[0].paths[0].points.size() == 3 &&
                    contains(shared[0].paths[0], 0, 1) && contains(shared[0].paths[0], 2, 1),
                "shared flat edge should appear once");
        const double missing[]{nan_value, nan_value, nan_value, nan_value};
        require(extract_contours({xy, xy, missing}).empty(), "empty finite domain must not invent contour levels");
        const double flat[]{1, 1, 1, 1};
        require(extract_contours({xy, xy, flat}).empty(), "constant domain must not invent contour levels");
    }

} // namespace

int main() {
    try {
        polar_projection();
        histograms();
        profiles();
        contour_geometry();
        contour_degeneracies();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "test_scientific_data: %s\n", error.what());
        return 1;
    }
}

#include "tcplot/scientific_data.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include "scientific_numeric.hpp"

namespace tcplot {
    namespace {

        using Point = PlotPoint2D;
        using Edge = std::pair<std::size_t, std::size_t>;

        struct PointHash {
            std::size_t operator()(Point p) const {
                const std::size_t x = std::hash<double>{}(p.x);
                const std::size_t y = std::hash<double>{}(p.y);
                return x ^ (y + 0x9e3779b9u + (x << 6) + (x >> 2));
            }
        };

        struct SamePoint {
            bool operator()(Point a, Point b) const {
                return a.x == b.x && a.y == b.y;
            }
        };

        // Compare products of distances from the level for the asymptotic
        // decider. Keep the exponent separate: squaring field magnitudes may
        // overflow or underflow, even for four well-defined edge crossings.
        std::pair<int, double> diagonal_product(double a, double b, double level) {
            const auto distance = [level](double value) -> std::pair<int, double> {
                const double delta = value - level;
                const bool overflow = !std::isfinite(delta);
                const double scaled = overflow ? value * 0.5 - level * 0.5 : delta;
                int exponent = 0;
                const double fraction = std::frexp(std::abs(scaled), &exponent);
                return {exponent + (overflow ? 1 : 0), fraction};
            };
            const auto [ea, fa] = distance(a);
            const auto [eb, fb] = distance(b);
            if (fa == 0.0 || fb == 0.0)
                return {std::numeric_limits<int>::min(), 0.0};
            int exponent = 0;
            const double fraction = std::frexp(fa * fb, &exponent);
            return {ea + eb + exponent, fraction};
        }

        // All neighbouring cells evaluate shared edges in increasing axis
        // order. Thus coordinates compare exactly, including at a grid node,
        // without a tolerance that could merge nearby but distinct components.
        class ContourBuilder {
        public:
            ContourBuilder(GridView grid, double level)
                : grid_(grid),
                  level_(level) {}

            std::vector<ContourPath> build() {
                const auto columns = grid_.x.size();
                for (std::size_t row = 0; row + 1 < grid_.y.size(); ++row) {
                    for (std::size_t column = 0; column + 1 < columns; ++column) {
                        const std::size_t start = row * columns + column;
                        cell({start, start + 1, start + columns + 1, start + columns});
                    }
                }
                connect_flat_edges();
                std::vector<ContourPath> result;
                // End paths at junctions instead of arbitrarily connecting
                // branches that meet exactly at a level-valued sample.
                for (auto& node : nodes_)
                    node.junction = node.neighbours.size() != 2;
                for (std::size_t i = 0; i < nodes_.size(); ++i) {
                    if (nodes_[i].junction) {
                        while (!nodes_[i].neighbours.empty())
                            result.push_back(trace(i));
                    }
                }
                // Only closed rings remain.
                for (std::size_t i = 0; i < nodes_.size(); ++i) {
                    if (!nodes_[i].neighbours.empty())
                        result.push_back(trace(i));
                }
                return result;
            }

        private:
            struct Node {
                Point point;
                std::vector<std::size_t> neighbours;
                bool junction = false;
            };

            Point location(std::size_t index) const {
                return {grid_.x[index % grid_.x.size()], grid_.y[index / grid_.x.size()]};
            }

            Point crossing(Edge edge) const {
                const auto [i, j] = edge;
                const auto a = location(i);
                const auto b = location(j);
                const double t = detail::axis_fraction(level_, grid_.z[i], grid_.z[j]);
                return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t)};
            }

            void cell(const std::array<std::size_t, 4>& corners) {
                std::array<double, 4> z;
                unsigned mask = 0;
                unsigned equal = 0;
                for (std::size_t i = 0; i < 4; ++i) {
                    z[i] = grid_.z[corners[i]];
                    if (std::isnan(z[i]))
                        return;
                    if (z[i] > level_)
                        mask |= 1u << i;
                    if (z[i] == level_)
                        ++equal;
                }
                if (equal == 4 || (equal == 0 && (mask == 0 || mask == 15)))
                    return;
                // Bottom, right, top, left. The corners start at bottom left.
                const std::array<Edge, 4> edges{{
                    {corners[0], corners[1]},
                    {corners[1], corners[2]},
                    {corners[3], corners[2]},
                    {corners[0], corners[3]},
                }};
                if (equal >= 2 && collect_flat_edges(edges))
                    return;

                std::array<Point, 4> hits;
                std::size_t count = 0;
                for (const auto& edge : edges) {
                    if ((grid_.z[edge.first] > level_) != (grid_.z[edge.second] > level_))
                        hits[count++] = crossing(edge);
                }
                if (count == 2) {
                    segment(hits[0], hits[1]);
                } else if (count == 4) {
                    const auto d02 = diagonal_product(z[0], z[2], level_);
                    const auto d13 = diagonal_product(z[1], z[3], level_);
                    if (d02 > d13) {
                        segment(hits[0], hits[1]);
                        segment(hits[2], hits[3]);
                    } else if (d02 < d13) {
                        segment(hits[0], hits[3]);
                        segment(hits[1], hits[2]);
                    } else {
                        // The level goes exactly through the bilinear saddle.
                        // The two branches are straight lines on this cell.
                        segment(hits[0], hits[2]);
                        segment(hits[1], hits[3]);
                    }
                }
            }

            bool collect_flat_edges(const std::array<Edge, 4>& edges) {
                bool found = false;
                for (std::size_t i = 0; i < 4; ++i) {
                    const auto edge = edges[i];
                    if (grid_.z[edge.first] != level_ || grid_.z[edge.second] != level_)
                        continue;
                    found = true;
                    auto& splits = flat_edges_[edge];
                    const Edge opposite = edges[(i + 2) % 4];
                    const double a = grid_.z[opposite.first];
                    const double b = grid_.z[opposite.second];
                    if ((a < level_ && b > level_) || (a > level_ && b < level_)) {
                        // One whole side is at the level. The bilinear field
                        // factors into that side and a perpendicular branch.
                        const Point hit = crossing(opposite);
                        const Point start = location(edge.first);
                        const Point split = i % 2 == 0 ? Point{hit.x, start.y} : Point{start.x, hit.y};
                        splits.push_back(split);
                        segment(hit, split);
                    }
                }
                return found;
            }

            void connect_flat_edges() {
                for (auto& [edge, splits] : flat_edges_) {
                    std::sort(splits.begin(), splits.end(), [](Point a, Point b) {
                        return a.x < b.x || (a.x == b.x && a.y < b.y);
                    });
                    auto last = location(edge.first);
                    for (Point split : splits) {
                        segment(last, split);
                        last = split;
                    }
                    segment(last, location(edge.second));
                }
            }

            std::size_t node(Point point) {
                const auto [pos, inserted] = index_.try_emplace(point, nodes_.size());
                if (inserted)
                    nodes_.push_back({point, {}});
                return pos->second;
            }

            void segment(Point a, Point b) {
                if (SamePoint{}(a, b))
                    return;
                const auto from = node(a);
                const auto to = node(b);
                auto& neighbours = nodes_[from].neighbours;
                if (std::find(neighbours.begin(), neighbours.end(), to) != neighbours.end())
                    return;
                neighbours.push_back(to);
                nodes_[to].neighbours.push_back(from);
            }

            ContourPath trace(std::size_t start) {
                ContourPath path;
                std::size_t current = start;
                path.points.push_back(nodes_[current].point);
                do {
                    auto& forward = nodes_[current].neighbours;
                    const auto next = forward.back();
                    forward.pop_back();
                    auto& reverse = nodes_[next].neighbours;
                    reverse.erase(std::find(reverse.begin(), reverse.end(), current));
                    if (next == start) {
                        path.closed = true;
                        break;
                    }
                    path.points.push_back(nodes_[next].point);
                    current = next;
                } while (!nodes_[current].junction);
                return path;
            }

            GridView grid_;
            double level_;
            std::vector<Node> nodes_;
            std::unordered_map<Point, std::size_t, PointHash, SamePoint> index_;
            // Handling whole edges separately prevents duplicate lines on
            // plateaux and preserves junctions from either adjacent cell.
            std::map<Edge, std::vector<Point>> flat_edges_;
        };

    } // namespace

    std::vector<ContourLevel> extract_contours(GridView grid, std::span<const double> levels, std::size_t count) {
        validate_grid(grid);
        if (grid.x.size() < 2 || grid.y.size() < 2)
            throw std::invalid_argument("contours need at least two rows and two columns");
        std::vector<ContourLevel> result;
        count = levels.empty() ? count : levels.size();
        if (count == 0 || count > result.max_size())
            throw std::invalid_argument("invalid contour level count");
        for (double value : levels) {
            if (!std::isfinite(value))
                throw std::invalid_argument("contour levels must be finite");
        }
        double lo = std::numeric_limits<double>::infinity();
        double hi = -lo;
        for (double value : grid.z) {
            if (!std::isnan(value)) {
                lo = std::min(lo, value);
                hi = std::max(hi, value);
            }
        }
        if (levels.empty() && lo >= hi)
            return result;
        result.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            double value;
            if (levels.empty()) {
                value = std::lerp(lo, hi, static_cast<double>(i + 1) / static_cast<double>(count + 1));
                if (value <= lo || value >= hi || (!result.empty() && value <= result.back().level))
                    throw std::invalid_argument("field range cannot represent the requested contour levels");
            } else {
                value = levels[i];
            }
            auto& output = result.emplace_back();
            output.level = value;
            if (lo < hi && value >= lo && value <= hi)
                output.paths = ContourBuilder(grid, value).build();
        }
        return result;
    }

} // namespace tcplot

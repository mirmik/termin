#include "lightmap_internal.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace termin::bake {
    namespace {
        using Color = std::array<double, 4>;
        using Settings = StaticVisibility::TransportSettings;

        struct Row {
            // Difference of the two bilinear samples at one world point.
            std::array<uint32_t, 8> indices;
            std::array<float, 8> weights;
        };

        struct Variable {
            uint32_t pixel;
            float blocked_weight = 0;
            double weight = 0;
            Color value{}, gradient{};
        };

        // Minimize squared differences at seam samples, with a weak penalty
        // for changing the baked texels. Accumulate all residuals before each
        // update, so one seam cannot overwrite another at a chart corner.
        class SeamSolver {
            static constexpr size_t batch_size = 262144;
            std::vector<uint32_t> slots_;
            std::vector<Variable> variables_;
            std::vector<Row> rows_, blocked_;
            float* pixels_;

        public:
            SeamSolver(size_t size, float* pixels)
                : slots_(size, UINT32_MAX),
                  pixels_(pixels) {}

            void add(Row row, bool visible) {
                if (!visible) {
                    // A later visible sample may still use the same texels.
                    // Do not create variables for the occluded footprint alone.
                    blocked_.push_back(row);
                } else {
                    add_visible(row);
                }
                // Bound scratch memory even for millions of disconnected charts.
                if (rows_.size() + blocked_.size() == batch_size)
                    solve();
            }

        private:
            void add_visible(Row row) {
                for (size_t j = 0; j < 8; ++j) {
                    const uint32_t pixel = row.indices[j];
                    auto& slot = slots_[pixel];
                    if (slot == UINT32_MAX) {
                        slot = static_cast<uint32_t>(variables_.size());
                        auto& var = variables_.emplace_back();
                        var.pixel = pixel;
                        std::copy_n(pixels_ + pixel * 4, 4, var.value.begin());
                    }
                    row.indices[j] = slot;
                    variables_[slot].weight += std::abs(row.weights[j]);
                }
                rows_.push_back(row);
            }

        public:
            void solve() {
                // Protect the original value at each shared tap independently.
                // No residual or colour is transferred across a blocked path.
                for (const Row& row : blocked_) {
                    for (size_t j = 0; j < 8; ++j) {
                        const auto slot = slots_[row.indices[j]];
                        if (slot != UINT32_MAX)
                            variables_[slot].blocked_weight += std::abs(row.weights[j]);
                    }
                }
                blocked_.clear();
                for (int step = 0; step < 48; ++step) {
                    for (const Row& row : rows_) {
                        Color error{};
                        for (size_t j = 0; j < 8; ++j) {
                            const auto& value = variables_[row.indices[j]].value;
                            for (size_t c = 0; c < 4; ++c)
                                error[c] += row.weights[j] * value[c];
                        }
                        for (size_t j = 0; j < 8; ++j) {
                            auto& grad = variables_[row.indices[j]].gradient;
                            for (size_t c = 0; c < 4; ++c)
                                grad[c] += row.weights[j] * error[c];
                        }
                    }
                    for (auto& var : variables_) {
                        const float* original = pixels_ + 4 * var.pixel;
                        // Each side sums to one. Normalizing by total absolute
                        // weight bounds the step even at high-valence vertices.
                        const double regularization = 0.002 + 0.02 * var.blocked_weight;
                        const double rate = 0.85 / (var.weight + regularization);
                        for (size_t c = 0; c < 4; ++c) {
                            const double grad = var.gradient[c] + regularization * (var.value[c] - original[c]);
                            var.value[c] = std::max(0.0, var.value[c] - rate * grad);
                        }
                        var.value[0] = std::min(var.value[0], 1.0);
                        var.gradient = {};
                    }
                }
                for (const auto& var : variables_) {
                    for (size_t c = 0; c < 4; ++c) {
                        if (var.value[c] > std::numeric_limits<float>::max())
                            throw std::overflow_error("stitched lightmap exceeds float32 range");
                        pixels_[4 * var.pixel + c] = static_cast<float>(var.value[c]);
                    }
                    slots_[var.pixel] = UINT32_MAX;
                }
                rows_.clear();
                variables_.clear();
            }
        };

        // Pixel centres are integers, as in the coverage rasterizer.
        void footprint(Row& row, size_t side, Vec3 point, size_t width, size_t height) {
            const double x = std::clamp(point.x, 0., double(width - 1));
            const double y = std::clamp(point.y, 0., double(height - 1));
            const auto u = static_cast<size_t>(x), v = static_cast<size_t>(y);
            const double dx = x - u, dy = y - v;
            for (size_t j = 0; j < 4; ++j) {
                const size_t a = std::min(u + (j & 1), width - 1);
                const size_t b = std::min(v + (j >> 1), height - 1);
                row.indices[side * 4 + j] = static_cast<uint32_t>(b * width + a);
                row.weights[side * 4 + j] =
                    static_cast<float>((side ? -1 : 1) * (j & 1 ? dx : 1 - dx) * (j & 2 ? dy : 1 - dy));
            }
        }

        size_t next_corner(size_t i) {
            return i % 3 == 2 ? i - 2 : i + 1;
        }

        Sample edge_midpoint(size_t i) {
            // Barycentric coordinates of the midpoint of side i % 3.
            return {static_cast<uint32_t>(i / 3), i % 3 == 2 ? 0.f : 0.5f, i % 3 == 0 ? 0.f : 0.5f};
        }

        // Reconstruct islands from the actual UVs, including layouts reused
        // from an earlier bake. A wall can belong to the same mesh section.
        std::vector<uint32_t> chart_ids(std::span<const Neighbors> adjacent, const float* uv) {
            auto equal = [uv](size_t a, size_t b) {
                return uv[2 * a] == uv[2 * b] && uv[2 * a + 1] == uv[2 * b + 1];
            };
            std::vector<uint32_t> ids(adjacent.size(), UINT32_MAX);
            std::vector<size_t> queue;
            for (size_t seed = 0; seed < adjacent.size(); ++seed) {
                if (ids[seed] != UINT32_MAX)
                    continue;
                ids[seed] = static_cast<uint32_t>(seed);
                queue.clear();
                queue.push_back(seed);
                for (size_t k = 0; k < queue.size(); ++k) {
                    const size_t face = queue[k];
                    for (size_t side = 0; side < 3; ++side) {
                        const size_t a = 3 * face + side, b = adjacent[face][side];
                        if (b == SIZE_MAX || ids[b / 3] != UINT32_MAX)
                            continue;
                        if (equal(a, next_corner(b)) && equal(next_corner(a), b)) {
                            ids[b / 3] = ids[seed];
                            queue.push_back(b / 3);
                        }
                    }
                }
            }
            return ids;
        }

        bool visible(const Row& row,
                     Vec3 start,
                     const StaticVisibility& visibility,
                     const float* vertices,
                     const Settings& settings,
                     std::span<const Texel> cover,
                     const StaticVisibility::ReceiverGroups& charts) {
            for (size_t j = 0; j < 8; ++j) {
                if (row.weights[j] == 0)
                    continue;
                // A gutter can carry a sample from the next texel inwards.
                // Test its actual origin, not the position of the UV border.
                const Sample donor = cover[row.indices[j]];
                if (!charts.contains(donor.face))
                    return false;
                const auto hit = lightmap_receiver(vertices, settings, donor);
                if (visibility.blocked(start, hit.point + hit.face * settings.bias, &charts))
                    return false;
            }
            return true;
        }
    } // namespace

    size_t stitch_lightmap(const StaticVisibility& visibility,
                           const float* vertices,
                           const float* uv,
                           size_t width,
                           size_t height,
                           const Settings& settings,
                           std::span<const Texel> cover,
                           std::span<const size_t> section_counts,
                           float* pixels) {
        const auto corner = [&](size_t i) {
            return Vec3{double(uv[2 * i]) * width - 0.5, double(uv[2 * i + 1]) * height - 0.5, 0};
        };
        const auto position = [&](size_t i) {
            const float* p = vertices + 3 * i;
            return Vec3{p[0], p[1], p[2]};
        };
        constexpr double smooth = 0.984807753012208;    // cos(10°)
        constexpr double max_bend = 0.9063077870366499; // cos(25°)
        SeamSolver solver(width * height, pixels);
        size_t accepted = 0, first = 0;
        for (size_t count : section_counts) {
            std::vector<Vec3> normals(count);
            const auto adjacent = lightmap_adjacency(vertices + 9 * first, normals);
            const auto ids = chart_ids(adjacent, uv + 6 * first);
            for (size_t i = 0; i < count * 3; ++i) {
                const size_t j = adjacent[i / 3][i % 3];
                if (j == SIZE_MAX || j < i || ids[i / 3] == ids[j / 3] || normals[i / 3].dot(normals[j / 3]) < max_bend)
                    continue;
                const StaticVisibility::ReceiverGroups charts{first, ids, ids[i / 3], ids[j / 3]};
                const size_t a = first * 3 + i, b = first * 3 + j;
                const Vec3 p = corner(a), q = corner(next_corner(a)), r = corner(next_corner(b)), s = corner(b);
                if (p == q || r == s)
                    continue;
                // A coarse, smoothly shaded slope can have a larger geometric
                // bend. Require matching shading normals there, and always
                // keep opposing receivers and sharp creases separate.
                const auto left = lightmap_receiver(vertices, settings, edge_midpoint(a));
                const auto right = lightmap_receiver(vertices, settings, edge_midpoint(b));
                const double alignment = left.face.dot(right.face);
                if (alignment < 0 || (alignment < smooth && left.normal.dot(right.normal) < smooth))
                    continue;
                const Vec3 start = position(a) + (left.face + right.face) * (0.5 * settings.bias);
                const Vec3 delta = position(next_corner(a)) - position(a);
                const double length = std::max((q - p).norm(), (s - r).norm());
                const size_t samples = std::max<size_t>(4, static_cast<size_t>(std::ceil(2 * length)));
                for (size_t k = 0; k < samples; ++k) {
                    const double t = (k + 0.5) / samples;
                    Row row;
                    footprint(row, 0, p + (q - p) * t, width, height);
                    footprint(row, 1, r + (s - r) * t, width, height);
                    const bool open = visible(row, start + delta * t, visibility, vertices, settings, cover, charts);
                    solver.add(row, open);
                    accepted += open;
                }
            }
            solver.solve();
            first += count;
        }
        return accepted;
    }
} // namespace termin::bake

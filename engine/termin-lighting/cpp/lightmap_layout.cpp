#include "lightmap_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace termin::bake {
    namespace {

        using Face = std::array<Vec3, 3>;
        using Point = std::array<float, 3>;

        Face face_at(const float* vertices, size_t i) {
            const float* p = vertices + i * 9;
            return {Vec3{p[0], p[1], p[2]}, Vec3{p[3], p[4], p[5]}, Vec3{p[6], p[7], p[8]}};
        }

        struct Edge {
            Point a, b;
            size_t face;
            unsigned char side;
            bool reversed;
        };

        // A strip can wind back above itself even if every face points
        // towards the projection plane. Test both sets of separating axes
        // in that plane. Only real shared vertices may touch the boundary.
        // Projected contact between different heights would share filter taps.
        bool separates(const Face& a, const Face& b, Vec3 normal) {
            for (int k = 0; k < 3; ++k) {
                const Vec3 from = a[k], to = a[(k + 1) % 3];
                const Vec3 inward = normal.cross(to - from);
                bool outside = true, before = false, after = false;
                for (Vec3 point : b) {
                    if (point == from || point == to)
                        continue;
                    const double side = inward.dot(point - from);
                    if (side < 0)
                        continue;
                    if (side == 0) {
                        // A collinear vertex beyond the segment is common on grids.
                        const Vec3 tangent = inward.cross(normal);
                        if (tangent.dot(point - from) < 0) {
                            before = true;
                            continue;
                        }
                        if (tangent.dot(point - to) > 0) {
                            after = true;
                            continue;
                        }
                    }
                    outside = false;
                    break;
                }
                // Two collinear points on opposite sides span the entire edge.
                if (outside && !(before && after))
                    return true;
            }
            return false;
        }

    } // namespace

    // Components are built separately per section. Matching positions
    // also join triangles across a seam in the artist's material UVs.
    std::vector<Neighbors> lightmap_adjacency(const float* vertices, std::span<Vec3> normals) {
        const size_t count = normals.size();
        std::vector<Edge> edges;
        edges.reserve(3 * count);
        for (size_t i = 0; i < count; ++i) {
            const auto p = face_at(vertices, i);
            if (!p[0].is_finite() || !p[1].is_finite() || !p[2].is_finite())
                throw std::invalid_argument("non-finite lightmap triangle");
            if (!(p[1] - p[0]).cross(p[2] - p[0]).try_normalized(normals[i], 0)) {
                normals[i] = Vec3::zero();
                continue;
            }
            for (unsigned char j = 0; j < 3; ++j) {
                const float* a = vertices + 9 * i + 3 * j;
                const float* b = vertices + 9 * i + 3 * ((j + 1) % 3);
                Edge edge{{a[0], a[1], a[2]}, {b[0], b[1], b[2]}, i, j, false};
                if (edge.b < edge.a) {
                    std::swap(edge.a, edge.b);
                    edge.reversed = true;
                }
                edges.push_back(edge);
            }
        }

        std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) {
            return std::tie(a.a, a.b, a.face) < std::tie(b.a, b.b, b.face);
        });
        std::vector<Neighbors> adjacent(count, {SIZE_MAX, SIZE_MAX, SIZE_MAX});
        for (size_t first = 0, end; first < edges.size(); first = end) {
            const auto& a = edges[first];
            end = first + 1;
            while (end < edges.size() && edges[end].a == a.a && edges[end].b == a.b)
                ++end;
            // Boundary, non-manifold and folded edges stay split.
            if (end != first + 2 || a.reversed == edges[first + 1].reversed)
                continue;
            const auto& b = edges[first + 1];
            adjacent[a.face][a.side] = 3 * b.face + b.side;
            adjacent[b.face][b.side] = 3 * a.face + a.side;
        }
        return adjacent;
    }

    namespace {
        std::vector<size_t> chart_roots(const float* vertices, size_t count, double density) {
            constexpr size_t unassigned = SIZE_MAX;
            std::vector<size_t> roots(count, unassigned);
            std::vector<Vec3> normals(count);
            const auto adjacent = lightmap_adjacency(vertices, normals);

            // Preserve large planar islands intact. On curved surfaces keep
            // the search local, bounding both overlap checks and empty space
            // in the rectangle of a winding, narrow strip.
            constexpr size_t max_patch = 64;
            constexpr double flat = 1.0 - 1e-8;
            constexpr double min_cos = 0.94; // ~20 degrees, at most 6% foreshortening.
            // Keep each new patch in a sphere whose diameter fits the atlas.
            // Existing large flat charts keep their original tight projection.
            auto too_far = [density](const Face& face, Vec3 origin) {
                return std::any_of(face.begin(), face.end(), [&](Vec3 p) {
                    return (p - origin).norm() * density > (lightmap_limit - 2) * 0.5;
                });
            };
            std::vector<size_t> queue;
            auto grow = [&](size_t seed, size_t limit, auto accept) {
                queue.clear();
                queue.push_back(seed);
                roots[seed] = seed;
                for (size_t q = 0; q < queue.size(); ++q) {
                    const size_t i = queue[q];
                    for (size_t edge : adjacent[i]) {
                        if (edge == SIZE_MAX)
                            continue;
                        const size_t j = edge / 3;
                        if (roots[j] != unassigned || !accept(i, j))
                            continue;
                        roots[j] = seed;
                        queue.push_back(j);
                        if (queue.size() == limit)
                            return;
                    }
                }
            };

            std::vector<size_t> small;
            for (size_t seed = 0; seed < count; ++seed) {
                if (normals[seed] == Vec3::zero()) {
                    roots[seed] = count; // Collapsed triangles have no fragments.
                    continue;
                }
                if (roots[seed] != unassigned)
                    continue;
                grow(seed, count, [&](size_t, size_t j) { return normals[seed].dot(normals[j]) >= flat; });
                const Vec3 origin = face_at(vertices, seed)[0];
                if (queue.size() <= max_patch && std::none_of(queue.begin(), queue.end(), [&](size_t j) {
                        return too_far(face_at(vertices, j), origin);
                    }))
                    small.insert(small.end(), queue.begin(), queue.end());
            }

            // Repartition only small islands. Compare against both the shared
            // edge and the fixed seed, so a sequence of slight bends cannot
            // rotate the chart away from its projection plane.
            for (size_t i : small)
                roots[i] = unassigned;
            for (size_t seed = 0; seed < count; ++seed) {
                if (roots[seed] != unassigned)
                    continue;
                const Vec3 normal = normals[seed];
                const Vec3 origin = face_at(vertices, seed)[0];
                grow(seed, max_patch, [&](size_t i, size_t j) {
                    if (normal.dot(normals[j]) < min_cos || normals[i].dot(normals[j]) < min_cos)
                        return false;
                    const Face candidate = face_at(vertices, j);
                    if (too_far(candidate, origin))
                        return false;
                    return std::all_of(queue.begin(), queue.end(), [&](size_t other) {
                        const Face face = face_at(vertices, other);
                        return separates(face, candidate, normal) || separates(candidate, face, normal);
                    });
                });
            }
            return roots;
        }

        struct Projection {
            Vec3 u, v;
            double x0, y0, dx, dy;
        };

        struct Chart {
            size_t first, width, height;
            Projection frame;
            size_t x = 0, y = 0;
        };

        // Fit a rectangle aligned with one of the first triangle's edges.
        // This keeps a rotated wall at its original texel density.
        Chart project(const float* vertices, size_t first, const std::vector<size_t>& next, double density) {
            const Face seed = face_at(vertices, first);
            const Vec3 normal = (seed[1] - seed[0]).cross(seed[2] - seed[0]).normalized_or(Vec3::zero(), 0);
            double best_area = std::numeric_limits<double>::infinity();
            Projection frame{};
            for (size_t edge = 0; edge < 3; ++edge) {
                const Vec3 u = (seed[(edge + 1) % 3] - seed[edge]).normalized_or(Vec3::zero(), 0);
                const Vec3 v = normal.cross(u);
                double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
                for (size_t i = first; i != next.size(); i = next[i]) {
                    for (Vec3 point : face_at(vertices, i)) {
                        const Vec3 d = point - seed[0];
                        const double x = u.dot(d), y = v.dot(d);
                        x0 = std::min(x0, x);
                        x1 = std::max(x1, x);
                        y0 = std::min(y0, y);
                        y1 = std::max(y1, y);
                    }
                }
                const double dx = x1 - x0, dy = y1 - y0;
                if (dx * dy < best_area && dx > 0 && dy > 0) {
                    frame = {u, v, x0, y0, dx, dy};
                    best_area = dx * dy;
                }
            }
            if (frame.dy > frame.dx) {
                std::swap(frame.u, frame.v);
                std::swap(frame.dx, frame.dy);
                std::swap(frame.x0, frame.y0);
            }
            if (!(frame.dy > 0) || frame.dx * density > lightmap_limit - 2)
                throw std::invalid_argument("lightmap chart exceeds 4096 pixels or has invalid extent. "
                                            "Reduce --lightmap-density or split the surface");
            // One replicated texel on all four sides covers every bilinear tap at LOD 0.
            const auto padded = [density](double length) {
                return std::max(size_t{1}, static_cast<size_t>(std::ceil(length * density))) + 2;
            };
            return {first, padded(frame.dx), padded(frame.dy), frame};
        }

        void pack(std::vector<Chart>& charts, LightmapLayout& layout, size_t area) {
            if (charts.empty())
                throw std::invalid_argument("no non-degenerate triangles for lightmaps");
            std::sort(charts.begin(), charts.end(), [](const auto& a, const auto& b) {
                if (a.height != b.height)
                    return a.height > b.height;
                if (a.width != b.width)
                    return a.width > b.width;
                return a.first < b.first;
            });
            size_t width = static_cast<size_t>(std::ceil(std::sqrt(static_cast<double>(area))));
            for (const auto& chart : charts)
                width = std::max(width, chart.width);
            // Decreasing-height shelves. Widen when a roughly square sheet
            // cannot fit the final shelf, never silently change texel density.
            for (;;) {
                size_t x = 0, y = 0, row = 0, used = 0;
                for (auto& chart : charts) {
                    if (x + chart.width > width) {
                        y += row;
                        x = row = 0;
                    }
                    chart.x = x;
                    chart.y = y;
                    row = std::max(row, chart.height);
                    x += chart.width;
                    used = std::max(used, x);
                }
                if (y + row <= lightmap_limit) {
                    layout.width = used;
                    layout.height = y + row;
                    layout.charts = charts.size();
                    return;
                }
                if (width >= lightmap_limit)
                    throw std::invalid_argument("cannot pack lightmap in 4096 x 4096. Reduce --lightmap-density");
                width = std::min(lightmap_limit, width * 2);
            }
        }

    } // namespace

    LightmapLayout lightmap_layout(const float* vertices,
                                   size_t triangle_count,
                                   std::span<const size_t> section_counts,
                                   double scene_density,
                                   std::span<const double> section_scales) {
        if (!std::isfinite(scene_density) || scene_density <= 0)
            throw std::invalid_argument("--lightmap-density must be positive and finite");
        if (!section_scales.empty() && section_scales.size() != section_counts.size())
            throw std::invalid_argument("expected one lightmap scale per receiver section");
        std::vector<size_t> next(triangle_count, triangle_count);
        std::vector<Chart> charts;
        size_t offset = 0, area = 0;
        for (size_t section = 0; section < section_counts.size(); ++section) {
            const size_t count = section_counts[section];
            const double density = scene_density * (section_scales.empty() ? 1.0 : section_scales[section]);
            if (!std::isfinite(density) || density <= 0)
                throw std::invalid_argument("lightmap receiver density must be positive and finite");
            if (count == 0 || count > triangle_count - offset)
                throw std::invalid_argument("invalid lightmap section size");
            const auto roots = chart_roots(vertices + 9 * offset, count, density);
            for (size_t i = count; i-- > 0;) {
                if (roots[i] == count || roots[i] == i)
                    continue;
                const size_t head = offset + roots[i];
                next[offset + i] = next[head];
                next[head] = offset + i;
            }
            for (size_t i = 0; i < count; ++i) {
                if (roots[i] != i)
                    continue;
                const auto chart = project(vertices, offset + i, next, density);
                area += chart.width * chart.height;
                if (area > lightmap_limit * lightmap_limit)
                    throw std::invalid_argument("lightmap area exceeds 4096 x 4096. Reduce --lightmap-density "
                                                "or reduce Lightmap Scale on large receivers");
                charts.push_back(chart);
            }
            offset += count;
        }
        if (offset != triangle_count)
            throw std::invalid_argument("lightmap sections do not cover all triangles");
        LightmapLayout layout{};
        pack(charts, layout, area);
        layout.uv.resize(triangle_count * 6);
        for (const Chart& chart : charts) {
            const auto& f = chart.frame;
            const Vec3 origin = face_at(vertices, chart.first)[0];
            for (size_t i = chart.first; i != triangle_count; i = next[i]) {
                const auto p = face_at(vertices, i);
                for (int j = 0; j < 3; ++j) {
                    const Vec3 d = p[j] - origin;
                    const double x = (f.u.dot(d) - f.x0) / f.dx;
                    const double y = (f.v.dot(d) - f.y0) / f.dy;
                    layout.uv[6 * i + 2 * j] = static_cast<float>((chart.x + 1 + x * (chart.width - 2)) / layout.width);
                    layout.uv[6 * i + 2 * j + 1] =
                        static_cast<float>((chart.y + 1 + y * (chart.height - 2)) / layout.height);
                }
            }
        }
        return layout;
    }
} // namespace termin::bake

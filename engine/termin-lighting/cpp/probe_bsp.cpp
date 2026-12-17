#include "static_visibility.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <stdexcept>
#include <tcbase/tc_log.hpp>

namespace termin::bake {
    namespace {
        constexpr double eps = 1e-7;
        constexpr uint32_t first_node = 256;
        constexpr uint32_t max_ref = (1u << 22) - 1;
        constexpr int max_depth = 16;
        constexpr int max_splits = 256;

        struct Plane {
            Vec3 n;
            double w;
            double distance(Vec3 p) const {
                return n.dot(p) + w;
            }
        };

        using Polygon = std::vector<Vec3>;

        // Retain the non-positive half-space.
        bool clip(Polygon& polygon, Polygon& next, Plane plane) {
            next.clear();
            Vec3 prev = polygon.back();
            double d0 = plane.distance(prev);
            for (Vec3 cur : polygon) {
                const double d1 = plane.distance(cur);
                if ((d0 < 0 && d1 > 0) || (d0 > 0 && d1 < 0))
                    next.push_back(prev + (cur - prev) * (d0 / (d0 - d1)));
                if (d1 <= 0)
                    next.push_back(cur);
                prev = cur;
                d0 = d1;
            }
            polygon.swap(next);
            return !polygon.empty();
        }

        bool clip_box(Polygon& polygon, Vec3 upper) {
            Polygon next;
            for (int k = 0; k < 3; ++k) {
                Vec3 n = Vec3::zero();
                n[k] = 1;
                if (!clip(polygon, next, {-n, 0}) || !clip(polygon, next, {n, -upper[k]}))
                    return false;
            }
            return true;
        }

        // A convex region needs only its vertices and their incident faces.
        // Two vertices on at least two common faces delimit an edge.
        struct Vertex {
            Vec3 p;
            uint32_t faces;
        };
        using Region = std::vector<Vertex>;

        Region unit_cube() {
            Region box;
            for (int i = 0; i < 8; ++i) {
                Vertex v{};
                for (int k = 0; k < 3; ++k) {
                    int bit = (i >> k) & 1;
                    v.p[k] = bit;
                    v.faces |= 1u << (2 * k + bit);
                }
                box.push_back(v);
            }
            return box;
        }

        bool split(const Region& input, Plane plane, uint32_t face, Region& negative, Region& positive) {
            bool below = false, above = false;
            for (const auto& v : input) {
                double d = plane.distance(v.p);
                below |= d < -eps;
                above |= d > eps;
            }
            if (!below || !above)
                return false;
            for (auto v : input) {
                const double d = plane.distance(v.p);
                if (std::abs(d) <= eps)
                    v.faces |= face;
                if (d <= eps)
                    negative.push_back(v);
                if (d >= -eps)
                    positive.push_back(v);
                if (d >= -eps)
                    continue;
                for (const auto& u : input) {
                    const auto common = v.faces & u.faces;
                    if (std::popcount(common) < 2)
                        continue;
                    const double other = plane.distance(u.p);
                    if (other <= eps)
                        continue;
                    Vertex cut{v.p + (u.p - v.p) * (d / (d - other)), common | face};
                    negative.push_back(cut);
                    positive.push_back(cut);
                }
            }
            return true;
        }

        void put(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
            for (unsigned i = 0; i < 4; ++i)
                bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
        }

        struct Edge {
            Vec3 a, b;
            size_t plane;
        };

        // A flat wall often produces the same tree in hundreds of cells.
        // Intern identical serialized subtrees without retaining a second
        // copy of the entire atlas during a large bake.
        struct NodeWriter {
            std::vector<uint8_t>& bytes;
            size_t roots_size;
            std::map<std::array<uint32_t, 6>, uint32_t> cache;

            uint32_t append(Plane plane, uint32_t left, uint32_t right) {
                if (left == right)
                    return left;
                std::array<uint32_t, 6> record{0, 0, 0, 0, left, right};
                for (int k = 0; k < 4; ++k) {
                    float value = static_cast<float>(k == 3 ? plane.w : plane.n[k]);
                    record[k] = std::bit_cast<uint32_t>(value == 0 ? 0.0f : value);
                }
                const auto offset = bytes.size();
                const auto ref = uint32_t(first_node + (offset - roots_size) / 24);
                auto [it, inserted] = cache.emplace(record, ref);
                if (!inserted)
                    return it->second;
                if (ref > max_ref)
                    throw std::length_error("probe BSP exceeds atlas reference capacity");
                bytes.resize(offset + 24);
                for (size_t i = 0; i < record.size(); ++i)
                    put(bytes, offset + 4 * i, record[i]);
                if (cache.size() == 65536)
                    cache.clear();
                return ref;
            }
        };

        struct Cell {
            const StaticVisibility& field;
            Vec3 base;
            Vec3 extent;
            std::array<Vec3, 8> probes;
            NodeWriter& writer;
            std::vector<Plane> planes;
            std::vector<Edge> edges;
            std::vector<Polygon> shadows;
            std::array<Plane, max_depth> path{};
            int splits = 0;
            bool limited = false;

            Vec3 local(Vec3 p) const {
                const Vec3 d = p - base;
                return {d.x / extent.x, d.y / extent.y, d.z / extent.z};
            }

            size_t insert_plane(Vec3 normal, Vec3 point) {
                Vec3 n;
                if (!normal.try_normalized(n, 1e-12))
                    return SIZE_MAX;
                double w = -n.dot(point);
                for (size_t i = 0; i < planes.size(); ++i) {
                    const auto& p = planes[i];
                    const double sign = n.dot(p.n) < 0 ? -1 : 1;
                    if (std::abs(w - sign * p.w) < eps && (n - p.n * sign).norm() < eps)
                        return i;
                }
                if (planes.size() >= max_splits) {
                    limited = true;
                    return SIZE_MAX;
                }
                planes.push_back({n, w});
                return planes.size() - 1;
            }

            // Clip the actual triangle to the hull of the receiver and its
            // eight probes. A neighbouring triangle's infinite plane alone
            // must never classify an otherwise empty cell.
            void add(Vec3 a, Vec3 b, Vec3 c, Vec3 upper) {
                Polygon polygon{a, b, c};
                if (!clip_box(polygon, upper))
                    return;
                const auto id = insert_plane((b - a).cross(c - a), a);
                if (id == SIZE_MAX)
                    return;
                // Keep only silhouettes inside the cell. Adjacent coplanar
                // triangles cancel their shared edge (e.g. a quad diagonal).
                Vec3 prev = polygon.back();
                for (Vec3 cur : polygon) {
                    const Vec3 start = prev;
                    prev = cur;
                    if ((cur - start).norm() <= eps)
                        continue;
                    bool boundary = false;
                    for (int k = 0; k < 3; ++k)
                        boundary |=
                            (start[k] < eps && cur[k] < eps) || (start[k] > upper[k] - eps && cur[k] > upper[k] - eps);
                    if (boundary)
                        continue;
                    auto it = std::find_if(edges.begin(), edges.end(), [&](const Edge& e) {
                        return e.plane == id && (((start - e.a).norm() < eps && (cur - e.b).norm() < eps) ||
                                                 ((cur - e.a).norm() < eps && (start - e.b).norm() < eps));
                    });
                    if (it != edges.end())
                        edges.erase(it);
                    else if (edges.size() < max_splits)
                        edges.push_back({start, cur, id});
                    else
                        limited = true;
                }
            }

            void silhouettes() {
                // Visibility can also change when a segment grazes the end
                // of a finite wall. Project each exposed edge from each probe.
                for (const auto& e : edges) {
                    for (auto probe : probes) {
                        const Vec3 p = local(probe);
                        Vec3 n;
                        if (!(e.b - e.a).cross(p - e.a).try_normalized(n, 1e-12))
                            continue;
                        // Extrude the edge away from p beyond the farthest
                        // possible receiver, then clip to the unit cell.
                        const double h = std::abs(planes[e.plane].distance(p));
                        if (h < 1e-10)
                            continue;
                        const double scale = (p.norm() + 2) / h;
                        Polygon shadow{e.a, e.b, p + (e.b - p) * scale, p + (e.a - p) * scale};
                        if (!clip_box(shadow, {1, 1, 1}))
                            continue;
                        if (planes.size() == max_splits) {
                            limited = true;
                            return;
                        }
                        planes.push_back({n, -n.dot(e.a)});
                        shadows.push_back(std::move(shadow));
                    }
                }
            }

            bool crosses_shadow(size_t index, unsigned depth) const {
                const size_t first = planes.size() - shadows.size();
                if (index < first)
                    return true;
                Polygon polygon = shadows[index - first], next;
                for (unsigned i = 0; i < depth; ++i)
                    if (!clip(polygon, next, path[i]))
                        return false;
                // Contact along an edge or vertex cannot split the interior.
                for (size_t i = 2; i < polygon.size(); ++i)
                    if ((polygon[i - 1] - polygon[0]).cross(polygon[i] - polygon[0]).norm() > 1e-12)
                        return true;
                return false;
            }

            uint32_t build(const Region& region, size_t index = 0, unsigned depth = 0) {
                for (; index < planes.size(); ++index) {
                    Region negative, positive;
                    const Plane plane = planes[index];
                    if (!split(region, plane, 1u << (6 + depth), negative, positive) || !crosses_shadow(index, depth))
                        continue;
                    if (depth == max_depth || splits == max_splits) {
                        limited = true;
                        break;
                    }
                    ++splits;
                    path[depth] = plane;
                    auto left = build(negative, index + 1, depth + 1);
                    path[depth] = {-plane.n, -plane.w};
                    auto right = build(positive, index + 1, depth + 1);
                    return writer.append(plane, left, right);
                }
                // Within one convex leaf no triangle or projected edge crosses
                // the interior, so one interior point suffices for all eight rays.
                Vec3 center = Vec3::zero();
                for (const auto& v : region)
                    center += v.p;
                for (int k = 0; k < 3; ++k)
                    center[k] *= extent[k] / region.size();
                const Vec3 start = base + center;
                uint32_t mask = 0;
                for (unsigned i = 0; i < 8; ++i)
                    if (!field.blocked(start, probes[i]))
                        mask |= 1u << i;
                return mask;
            }
        };
    } // namespace

    std::vector<uint8_t> StaticVisibility::probe_bsp(Vec3i shape, Vec3 origin, float spacing, float bias) const {
        if (!origin.is_finite() || !(spacing > 0) || !std::isfinite(spacing) || !(bias >= 0) || !std::isfinite(bias))
            throw std::invalid_argument("invalid probe BSP grid");
        size_t count = 1;
        for (int k = 0; k < 3; ++k) {
            if (shape[k] < 1 || size_t(shape[k]) > (1u << 22) / count)
                throw std::invalid_argument("invalid probe BSP size");
            count *= shape[k];
        }
        const size_t roots = count * 4;
        std::vector<uint8_t> bytes(roots);
        NodeWriter writer{bytes, roots, {}};
        for (size_t i = 0; i < roots; i += 4)
            put(bytes, i, 255);
        const auto box = unit_cube();
        // Use the very same float32 lattice as the ray tracer. Even
        // sub-ulp gaps would skip a wall coincident with a grid plane.
        const auto axes = probe_axes(shape, origin, spacing, 0);
        const auto upper = [&](int k, int i) -> double {
            return shape[k] > 1 ? axes[k][i + 1] : double(axes[k][i]) + spacing;
        };
        size_t limited = 0;
        for (int z = 0; z < std::max(1, shape.z - 1); ++z)
            for (int y = 0; y < std::max(1, shape.y - 1); ++y)
                for (int x = 0; x < std::max(1, shape.x - 1); ++x) {
                    const Vec3 base{axes[0][x], axes[1][y], axes[2][z]};
                    Vec3 end{upper(0, x), upper(1, y), upper(2, z)};
                    Cell cell{*this, base, end - base, {}, writer, {}, {}, {}};
                    end.z = float(end.z) + bias;
                    const Vec3 bounds = cell.local(end);
                    for (size_t i = 0; i < nodes_.size();) {
                        const auto& node = nodes_[i];
                        if (node.lower.x > end.x || node.lower.y > end.y || node.lower.z > end.z ||
                            node.upper.x < base.x || node.upper.y < base.y || node.upper.z < base.z) {
                            i = node.escape;
                            continue;
                        }
                        for (uint32_t j = 0; j < node.count; ++j) {
                            const auto& t = triangles_[node.first + j];
                            cell.add(cell.local(t.a.to_double()),
                                     cell.local(t.b.to_double()),
                                     cell.local(t.c.to_double()),
                                     bounds);
                        }
                        ++i;
                    }
                    if (cell.planes.empty())
                        continue;
                    for (size_t i = 0; i < 8; ++i) {
                        cell.probes[i] = {axes[0][std::min(shape.x - 1, x + int(i & 1))],
                                          axes[1][std::min(shape.y - 1, y + int((i >> 1) & 1))],
                                          axes[2][std::min(shape.z - 1, z + int(i >> 2))] + bias};
                    }
                    cell.silhouettes();
                    const uint32_t ref = cell.build(box);
                    put(bytes, 4 * ((size_t(z) * shape.y + y) * shape.x + x), ref);
                    limited += cell.limited;
                }
        if (limited)
            tc::Log::warn("[StaticVisibility] Probe BSP split budget reached in %zu cells", limited);
        return bytes;
    }
} // namespace termin::bake

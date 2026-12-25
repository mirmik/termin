#include "parallel_probes.hpp"
#include "static_visibility.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <memory>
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

        double area(const Polygon& polygon) {
            double sum = 0;
            for (size_t i = 2; i < polygon.size(); ++i)
                sum += (polygon[i - 1] - polygon[0]).cross(polygon[i] - polygon[0]).norm();
            return 0.5 * sum;
        }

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

        // Clip the actual edge graph. Near a degenerate cut,
        // shared face labels alone cannot establish adjacency.
        // Euler's bounds for a convex polyhedron with F <= 6 + max_depth
        // are V <= 2F - 4 and E <= 3F - 6, including a cut through a corner
        // treated as the limit of cuts just past that corner.
        constexpr int max_faces = 6 + max_depth;
        constexpr int max_vertices = 2 * max_faces - 4;
        constexpr int max_edges = 3 * max_faces - 6;

        struct Region {
            struct Segment {
                int a, b;
                int face0, face1;
            };
            std::array<Vec3, max_vertices> points;
            std::array<Segment, max_edges> edges;
            int vertices = 0, segments = 0;

            double box_volume() const {
                Vec3 lo = points[0], hi = points[0];
                for (int i = 1; i < vertices; ++i) {
                    lo = lo.cwise_min(points[i]);
                    hi = hi.cwise_max(points[i]);
                }
                const Vec3 size = hi - lo;
                return size.x * size.y * size.z;
            }

            int vertex(Vec3 p) {
                if (vertices == max_vertices)
                    throw std::logic_error("probe BSP vertex capacity exceeded");
                points[vertices] = p;
                return vertices++;
            }

            void edge(int a, int b, int face0, int face1) {
                if (segments == max_edges)
                    throw std::logic_error("probe BSP edge capacity exceeded");
                edges[segments++] = {a, b, face0, face1};
            }
        };

        Region unit_cube() {
            Region box{};
            for (int i = 0; i < 8; ++i)
                box.vertex({double(i & 1), double((i >> 1) & 1), double(i >> 2)});
            for (int i = 0; i < 8; ++i) {
                for (int k = 0; k < 3; ++k) {
                    if (i & (1 << k))
                        continue;
                    const auto face = [i](int axis) {
                        return 2 * axis + ((i >> axis) & 1);
                    };
                    box.edge(i, i | (1 << k), face((k + 1) % 3), face((k + 2) % 3));
                }
            }
            return box;
        }

        using Distances = std::array<double, max_vertices>;

        bool straddles(const Region& input, Plane plane, Distances& distances) {
            bool below = false, above = false;
            for (int i = 0; i < input.vertices; ++i) {
                const double d = plane.distance(input.points[i]);
                distances[i] = d;
                below |= d < -eps;
                above |= d > eps;
            }
            return below && above;
        }

        // Keep the cut in general position. A plane through an existing
        // vertex creates zero-length edges. Later cuts can classify their
        // endpoints differently due to roundoff. Pick an empty interval
        // within the same tolerance used to reject tangential splits.
        void separate_vertices(Plane& plane, Distances& d, int count) {
            constexpr double clearance = eps / (4 * max_vertices);
            // Each shift clears one more vertex permanently and moves by
            // at most 3 * clearance, so the total shift stays below eps.
            double offset = 0;
            for (int i = 0; i < count; ++i) {
                if (std::abs(d[i] - offset) < clearance) {
                    offset = d[i] + 2 * clearance;
                    i = -1; // Recheck earlier vertices against the new offset.
                }
            }
            if (offset == 0)
                return;
            plane.w -= offset;
            for (int i = 0; i < count; ++i)
                d[i] -= offset;
        }

        void split(const Region& input, const Distances& d, int face, Region& negative, Region& positive) {
            std::array<int, max_vertices> index;
            for (int i = 0; i < input.vertices; ++i)
                index[i] = (d[i] <= 0 ? negative : positive).vertex(input.points[i]);

            // The intersection with each old convex face is a segment.
            // Connect its two endpoints to close both halves of the cut.
            struct Endpoint {
                int neg, pos;
            };
            std::array<Endpoint, max_faces> first;
            first.fill({-1, -1});
            for (int i = 0; i < input.segments; ++i) {
                auto [a, b, f0, f1] = input.edges[i];
                if (d[a] > d[b])
                    std::swap(a, b);
                if (d[b] <= 0 || d[a] > 0) {
                    (d[b] <= 0 ? negative : positive).edge(index[a], index[b], f0, f1);
                    continue;
                }
                const Vec3 p = input.points[a] + (input.points[b] - input.points[a]) * (d[a] / (d[a] - d[b]));
                const int neg = negative.vertex(p);
                const int pos = positive.vertex(p);
                negative.edge(index[a], neg, f0, f1);
                positive.edge(pos, index[b], f0, f1);
                for (int f : {f0, f1}) {
                    auto& start = first[f];
                    if (start.neg == -1) {
                        start = {neg, pos};
                    } else {
                        if (start.neg == -2)
                            throw std::logic_error("probe BSP face crossed more than twice");
                        negative.edge(start.neg, neg, f, face);
                        positive.edge(start.pos, pos, f, face);
                        start = {-2, -2};
                    }
                }
            }
        }

        void put(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
            for (unsigned i = 0; i < 4; ++i)
                bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
        }

        struct Edge {
            Vec3 a, b;
            // Per probe, which sides of this directed edge are covered
            // in projection? Only a one-sided edge casts a silhouette.
            unsigned left = 0, right = 0;
        };

        struct Cut {
            Plane plane;
            double priority;
            Polygon shadow; // Empty for a surface plane.
        };

        using Record = std::array<uint32_t, 6>;

        // Each worker emits postorder records with cell-local references.
        // Masks (0..255) need no translation when merging into the atlas.
        struct CellResult {
            std::vector<Record> records;
            uint32_t root = 255;
            bool limited = false;

            uint32_t append(Plane plane, uint32_t left, uint32_t right) {
                if (left == right)
                    return left;
                Record record{0, 0, 0, 0, left, right};
                for (int k = 0; k < 4; ++k) {
                    float value = static_cast<float>(k == 3 ? plane.w : plane.n[k]);
                    record[k] = std::bit_cast<uint32_t>(value == 0 ? 0.0f : value);
                }
                records.push_back(record);
                return first_node + static_cast<uint32_t>(records.size() - 1);
            }
        };

        // A flat wall often produces the same tree in hundreds of cells.
        // Intern identical serialized subtrees without retaining a second
        // copy of the entire atlas during a large bake.
        struct NodeWriter {
            std::vector<uint8_t>& bytes;
            size_t roots_size;
            std::map<Record, uint32_t> cache;

            uint32_t append(const Record& record) {
                if (record[4] == record[5])
                    return record[4];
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

            uint32_t merge(const CellResult& result) {
                std::array<uint32_t, max_splits> refs;
                const auto resolve = [&](uint32_t ref) {
                    return ref < first_node ? ref : refs[ref - first_node];
                };
                for (size_t i = 0; i < result.records.size(); ++i) {
                    Record record = result.records[i];
                    record[4] = resolve(record[4]);
                    record[5] = resolve(record[5]);
                    refs[i] = append(record);
                }
                return resolve(result.root);
            }
        };

        // The entire construction queue is bounded by the split budget.
        // Reuse it across cells. Children are always consecutive and have
        // larger indices than their parent, so reverse order is child-first.
        struct Branch {
            Region region;
            std::array<Plane, max_depth> path;
            unsigned depth = 0;
            size_t next_plane = 0;
            Plane divider;
            size_t first_child = 0;
            uint32_t ref = 0;
        };
        using Tree = std::array<Branch, 2 * max_splits + 1>;

        struct Pending {
            double volume;
            size_t index;
            bool operator<(const Pending& other) const {
                return volume == other.volume ? index > other.index : volume < other.volume;
            }
        };

        struct Cell {
            const StaticVisibility& field;
            Vec3 base;
            Vec3 extent;
            CellResult& writer;
            std::array<Vec3, 8> probes{}, local_probes{};
            std::vector<Cut> cuts{};
            std::vector<Edge> edges{};
            bool limited = false;

            Vec3 local(Vec3 p) const {
                const Vec3 d = p - base;
                return {d.x / extent.x, d.y / extent.y, d.z / extent.z};
            }

            void add_face(Plane face, double coverage) {
                // Crossing a surface can change visibility to several
                // corners (half the probes on average), a shadow only one.
                const double priority = coverage * (probes.size() / 2);
                for (auto& cut : cuts) {
                    const auto& p = cut.plane;
                    const double sign = face.n.dot(p.n) < 0 ? -1 : 1;
                    if (std::abs(face.w - sign * p.w) < eps && (face.n - p.n * sign).norm() < eps) {
                        cut.priority += priority;
                        return;
                    }
                }
                if (cuts.size() == max_splits) {
                    limited = true;
                    return;
                }
                cuts.push_back({face, priority, {}});
            }

            void add_edge(Vec3 a, Vec3 b, unsigned left, unsigned right) {
                // This is a topology test. Merging opposite edges of a
                // very thin triangle can erase a full-length silhouette.
                constexpr double match = 1e-10;
                for (auto& e : edges) {
                    if ((a - e.a).norm() < match && (b - e.b).norm() < match) {
                        e.left |= left;
                        e.right |= right;
                        return;
                    }
                    if ((a - e.b).norm() < match && (b - e.a).norm() < match) {
                        e.left |= right;
                        e.right |= left;
                        return;
                    }
                }
                if (edges.size() == max_splits) {
                    limited = true;
                    return;
                }
                edges.push_back({a, b, left, right});
            }

            // Clip the actual triangle to the hull of the receiver and its
            // eight probes. A neighbouring triangle's infinite plane alone
            // must never classify an otherwise empty cell.
            void add(Vec3 a, Vec3 b, Vec3 c, Vec3 upper) {
                Polygon polygon{a, b, c};
                if (!clip_box(polygon, upper))
                    return;
                Vec3 normal;
                if (!(b - a).cross(c - a).try_normalized(normal, 1e-12))
                    return;
                const Plane face{normal, -normal.dot(a)};
                add_face(face, area(polygon));
                // Clipping preserves winding. Reversing the input flips
                // both the face normal and the direction of every edge.
                unsigned left = 0, right = 0;
                for (size_t i = 0; i < probes.size(); ++i) {
                    const double d = face.distance(local_probes[i]);
                    if (d > 1e-10)
                        left |= 1u << i;
                    if (d < -1e-10)
                        right |= 1u << i;
                }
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
                    if (!boundary)
                        add_edge(start, cur, left, right);
                }
            }

            void silhouettes() {
                // Visibility can also change when a segment grazes the end
                // of a finite wall. Project each exposed edge from each probe.
                for (const auto& e : edges) {
                    const unsigned exposed = e.left ^ e.right;
                    if (!exposed)
                        continue;
                    const Vec3 axis = (e.b - e.a).normalized();
                    for (size_t i = 0; i < probes.size(); ++i) {
                        if (!(exposed & (1u << i)))
                            continue;
                        const Vec3 p = local_probes[i];
                        const Vec3 normal = axis.cross(p - e.a);
                        // Extrude the edge away from p beyond the farthest
                        // possible receiver. Distance to the edge line is
                        // a lower bound for distance to any point on it.
                        const double h = normal.norm();
                        if (h < 1e-10)
                            continue;
                        const double scale = (p.norm() + 2) / h;
                        Polygon shadow{e.a, e.b, p + (e.b - p) * scale, p + (e.a - p) * scale};
                        if (!clip_box(shadow, {1, 1, 1}))
                            continue;
                        if (cuts.size() == max_splits) {
                            limited = true;
                            return;
                        }
                        const Vec3 n = normal / h;
                        cuts.push_back({{n, -n.dot(e.a)}, area(shadow), std::move(shadow)});
                    }
                }
            }

            bool crosses_shadow(const Cut& cut, const Branch& branch) const {
                if (cut.shadow.empty())
                    return true;
                Polygon polygon = cut.shadow, next;
                for (unsigned i = 0; i < branch.depth; ++i)
                    if (!clip(polygon, next, branch.path[i]))
                        return false;
                // Contact along an edge or vertex cannot split the interior.
                for (size_t i = 2; i < polygon.size(); ++i)
                    if ((polygon[i - 1] - polygon[0]).cross(polygon[i] - polygon[0]).norm() > 1e-12)
                        return true;
                return false;
            }

            uint32_t build(Tree& tree) {
                // Cover large surfaces before small details. Among remaining
                // regions, spend the split budget on the largest boxes first.
                std::stable_sort(
                    cuts.begin(), cuts.end(), [](const Cut& a, const Cut& b) { return a.priority > b.priority; });
                std::array<Pending, max_splits + 1> queue;
                queue[0] = {1, 0};
                size_t pending = 1;
                size_t count = 1;
                while (pending) {
                    std::pop_heap(queue.begin(), queue.begin() + pending);
                    Branch& node = tree[queue[--pending].index];
                    node.first_child = 0;
                    for (size_t j = node.next_plane; j < cuts.size(); ++j) {
                        Plane plane = cuts[j].plane;
                        Distances distances;
                        if (!straddles(node.region, plane, distances) || !crosses_shadow(cuts[j], node))
                            continue;
                        if (node.depth == max_depth || count == tree.size()) {
                            limited = true;
                            break;
                        }
                        separate_vertices(plane, distances, node.region.vertices);
                        node.divider = plane;
                        node.first_child = count;
                        for (int side = 0; side < 2; ++side) {
                            Branch& child = tree[count++];
                            child.region.vertices = child.region.segments = 0;
                            child.depth = node.depth + 1;
                            child.next_plane = j + 1;
                            std::copy_n(node.path.begin(), node.depth, child.path.begin());
                            child.path[node.depth] = side == 0 ? plane : Plane{-plane.n, -plane.w};
                        }
                        split(node.region,
                              distances,
                              6 + node.depth,
                              tree[node.first_child].region,
                              tree[node.first_child + 1].region);
                        for (size_t child = node.first_child; child < count; ++child) {
                            queue[pending++] = {tree[child].region.box_volume(), child};
                            std::push_heap(queue.begin(), queue.begin() + pending);
                        }
                        break;
                    }
                    if (!node.first_child)
                        node.ref = visibility(node.region);
                }
                while (count > 0) {
                    Branch& node = tree[--count];
                    const size_t child = node.first_child;
                    if (child)
                        node.ref = writer.append(node.divider, tree[child].ref, tree[child + 1].ref);
                }
                return tree[0].ref;
            }

            uint32_t visibility(const Region& region) const {
                // Without a budget cutoff the visibility mask is constant
                // inside a leaf. At the cutoff the centroid is an estimate.
                Vec3 center = Vec3::zero();
                for (int i = 0; i < region.vertices; ++i)
                    center += region.points[i];
                for (int k = 0; k < 3; ++k)
                    center[k] *= extent[k] / region.vertices;
                // A probe can lie exactly on a wall. Start the closed
                // segment there so a hit at t=0 cannot round past t=1.
                const Vec3 receiver = base + center;
                uint32_t mask = 0;
                for (unsigned i = 0; i < 8; ++i)
                    if (!field.blocked(probes[i], receiver))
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
        // Use the very same float32 lattice as the ray tracer. Even
        // sub-ulp gaps would skip a wall coincident with a grid plane.
        const auto axes = probe_axes(shape, origin, spacing, 0);
        const auto upper = [&](int k, int i) -> double {
            return shape[k] > 1 ? axes[k][i + 1] : double(axes[k][i]) + spacing;
        };
        const size_t nx = std::max(1, shape.x - 1);
        const size_t ny = std::max(1, shape.y - 1);
        const size_t cells = nx * ny * std::max(1, shape.z - 1);
        // Keep only a bounded window of unmerged records (at most 24 MiB).
        constexpr size_t batch = 4096, chunk = 4;
        struct Scratch {
            std::unique_ptr<Tree> tree;
            std::vector<const Triangle*> faces;
        };
        std::vector<Scratch> scratch(probe_workers(std::min(batch, cells), chunk));
        size_t limited = 0;
        for (size_t first = 0; first < cells; first += batch) {
            std::vector<CellResult> results(std::min(batch, cells - first));
            parallel_for_probes(results.size(), chunk, [&](size_t offset, size_t worker) {
                const size_t index = first + offset;
                const int x = int(index % nx), y = int(index / nx % ny), z = int(index / (nx * ny));
                const Vec3 base{axes[0][x], axes[1][y], axes[2][z]};
                Vec3 end{upper(0, x), upper(1, y), upper(2, z)};
                auto& result = results[offset];
                Cell cell{*this, base, end - base, result};
                end.z = float(end.z) + bias;
                const Vec3 bounds = cell.local(end);
                auto& [tree, faces] = scratch[worker];
                faces.clear();
                for (size_t i = 0; i < nodes_.size();) {
                    const auto& node = nodes_[i];
                    if (node.lower.x > end.x || node.lower.y > end.y || node.lower.z > end.z || node.upper.x < base.x ||
                        node.upper.y < base.y || node.upper.z < base.z) {
                        i = node.escape;
                        continue;
                    }
                    for (uint32_t j = 0; j < node.count; ++j)
                        faces.push_back(&triangles_[node.first + j]);
                    ++i;
                }
                std::sort(faces.begin(), faces.end(), [](const Triangle* a, const Triangle* b) {
                    return a->probe_rank < b->probe_rank;
                });
                if (faces.empty())
                    return;
                for (size_t i = 0; i < 8; ++i) {
                    cell.probes[i] = {axes[0][std::min(shape.x - 1, x + int(i & 1))],
                                      axes[1][std::min(shape.y - 1, y + int((i >> 1) & 1))],
                                      axes[2][std::min(shape.z - 1, z + int(i >> 2))] + bias};
                    cell.local_probes[i] = cell.local(cell.probes[i]);
                }
                for (const Triangle* t : faces)
                    cell.add(cell.local(t->a.to_double()),
                             cell.local(t->b.to_double()),
                             cell.local(t->c.to_double()),
                             bounds);
                if (cell.cuts.empty())
                    return;
                if (!tree) {
                    tree = std::make_unique<Tree>();
                    (*tree)[0].region = unit_cube();
                }
                cell.silhouettes();
                result.root = cell.build(*tree);
                result.limited = cell.limited;
            });
            // The intern cache, node numbers and file bytes follow grid order,
            // regardless of the order in which the workers finished.
            for (size_t offset = 0; offset < results.size(); ++offset) {
                const auto& result = results[offset];
                limited += result.limited;
                if (result.root == 255)
                    continue;
                const size_t index = first + offset;
                const size_t row = index / (nx * ny) * shape.y + index / nx % ny;
                put(bytes, 4 * (row * shape.x + index % nx), writer.merge(result));
            }
        }
        if (limited)
            tc::Log::warn("[StaticVisibility] Probe BSP split budget reached in %zu cells", limited);
        return bytes;
    }
} // namespace termin::bake

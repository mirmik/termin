#include <algorithm>
#include <cmath>
#include <map>
#include <tcbase/tc_log.hpp>
#include <termin/navmesh/surface_graph_builder.hpp>

namespace termin {
    namespace {
        constexpr double eps = 1e-4;
        Vec3 vector(const Vec3f& v) {
            return {v.x, v.y, v.z};
        }
        Vec3 center(const SurfaceFace& f) {
            Vec3 c{};
            for (auto p : f.vertices)
                c += p;
            return c / double(f.vertices.size());
        }
        Vec3 normal(const SurfaceFace& f) {
            return (f.vertices[1] - f.vertices[0]).cross(f.vertices[2] - f.vertices[0]).normalized();
        }
        bool overlap(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3& lo, Vec3& hi) {
            Vec3 u = b - a;
            double length = u.norm();
            if (length < eps)
                return false;
            u = u / length;
            if ((c - a).cross(u).norm() > eps || (d - a).cross(u).norm() > eps)
                return false;
            double t0 = (c - a).dot(u), t1 = (d - a).dot(u);
            double l = std::max(0., std::min(t0, t1)), r = std::min(length, std::max(t0, t1));
            if (r - l < eps)
                return false;
            lo = a + u * l;
            hi = a + u * r;
            return true;
        }
        void join(SurfaceGraph& g, size_t a, size_t b, Vec3 p, Vec3 q, bool reverse = true) {
            g.portals.push_back({a, b, p, q});
            if (reverse)
                g.portals.push_back({b, a, p, q});
        }
        std::vector<SurfaceBoundary> boundaries(const SurfaceGraph& g) {
            std::vector<SurfaceBoundary> result;
            for (size_t i = 0; i < g.faces.size(); ++i) {
                const auto& f = g.faces[i];
                if (f.poly_type || f.vertices.size() < 3)
                    continue;
                for (size_t e = 0; e < f.vertices.size(); ++e) {
                    Vec3 a = f.vertices[e], b = f.vertices[(e + 1) % f.vertices.size()], u = b - a;
                    double length = u.norm();
                    if (length < eps)
                        continue;
                    u = u / length;
                    std::vector<std::pair<double, double>> cuts;
                    for (auto pi : g.outgoing[i]) {
                        const auto& p = g.portals[pi];
                        Vec3 l, r;
                        if (overlap(a, b, p.a, p.b, l, r))
                            cuts.push_back({(l - a).dot(u), (r - a).dot(u)});
                    }
                    std::sort(cuts.begin(), cuts.end());
                    double t = 0;
                    for (auto [l, r] : cuts) {
                        if (l - t > eps)
                            result.push_back({i, a + u * t, a + u * l});
                        t = std::max(t, r);
                    }
                    if (length - t > eps)
                        result.push_back({i, a + u * t, b});
                }
            }
            return result;
        }
        // Clip an actual exposed boundary against the authored longitudinal interval.
        bool select_boundary(const SurfaceBoundary& b, Vec3 a, Vec3 z, double reach, SurfaceBoundary& out) {
            Vec3 u = z - a;
            double length = u.norm();
            if (length < eps)
                return false;
            u = u / length;
            Vec3 v = b.b - b.a;
            double vl = v.norm();
            if (vl < eps || std::abs(v.dot(u) / vl) < 0.95)
                return false;
            double t0 = (b.a - a).dot(u), t1 = (b.b - a).dot(u);
            double l = std::max(0., std::min(t0, t1)), r = std::min(length, std::max(t0, t1));
            if (r - l < eps)
                return false;
            Vec3 p = b.a + v * ((l - t0) / (t1 - t0)), q = b.a + v * ((r - t0) / (t1 - t0));
            if ((p - (a + u * l)).norm() > reach + eps || (q - (a + u * r)).norm() > reach + eps)
                return false;
            out = {b.face, p, q};
            return true;
        }
        size_t add_strip(SurfaceGraph& g, size_t face, Vec3 a, Vec3 b, Vec3 p, Vec3 q) {
            if ((a - p).norm() < eps && (b - q).norm() < eps)
                return face;
            SurfaceFace f = g.faces[face];
            f.vertices = {a, b, q, p};
            std::vector<Vec3> clean;
            for (auto v : f.vertices)
                if (clean.empty() || (v - clean.back()).norm() > eps)
                    clean.push_back(v);
            if (clean.size() > 1 && (clean.front() - clean.back()).norm() < eps)
                clean.pop_back();
            if (clean.size() < 3)
                return face;
            f.vertices = std::move(clean);
            size_t id = g.faces.size();
            g.faces.push_back(std::move(f));
            join(g, face, id, a, b);
            return id;
        }

        bool adjacent(const BakedSurfaceGraph& baked, uint64_t from, uint64_t to) {
            return from == to ||
                   std::binary_search(baked.neighbors.begin(), baked.neighbors.end(), std::pair{from, to});
        }
        template <class Emit> void shared_edges(const SurfaceFace& a, const SurfaceFace& b, Emit emit) {
            for (size_t x = 0; x < a.vertices.size(); ++x)
                for (size_t y = 0; y < b.vertices.size(); ++y) {
                    Vec3 l, r;
                    if (overlap(a.vertices[x],
                                a.vertices[(x + 1) % a.vertices.size()],
                                b.vertices[y],
                                b.vertices[(y + 1) % b.vertices.size()],
                                l,
                                r))
                        emit(l, r);
                }
        }
    } // namespace

    BakedSurfaceGraph bake_surface_graph(const DetourSurfaceSnapshot& mesh) {
        BakedSurfaceGraph baked;
        auto& graph = baked.graph;
        std::map<uint64_t, std::vector<size_t>> faces;
        std::map<uint64_t, const DetourSurfacePolygon*> polygons;
        for (const auto& p : mesh.polygons) {
            if (!p.flags)
                continue;
            uint64_t key = p.poly_ref;
            polygons[key] = &p;
            SurfaceFace f;
            f.poly_ref = p.poly_ref;
            f.poly_type = p.poly_type;
            f.area = p.area;
            f.user_id = p.user_id;
            auto add = [&](const auto& vertices) {
                f.vertices.clear();
                for (auto v : vertices)
                    f.vertices.push_back(vector(v));
                if (f.vertices.size() >= 3 &&
                    (f.vertices[1] - f.vertices[0]).cross(f.vertices[2] - f.vertices[0]).norm() < 1e-10)
                    return;
                faces[key].push_back(graph.faces.size());
                graph.faces.push_back(f);
            };
            if (!p.poly_type)
                for (const auto& tri : p.detail_triangles)
                    add(tri);
            else
                add(p.vertices);
        }

        // Preserve the original face order even for repeated and reverse-only links.
        std::vector<std::pair<size_t, size_t>> pairs;
        for (const auto& [ref, p] : polygons) {
            if (p->poly_type)
                continue;
            const auto& group = faces[ref];
            for (size_t a = 0; a < group.size(); ++a)
                for (size_t b = a + 1; b < group.size(); ++b)
                    pairs.emplace_back(group[a], group[b]);
            for (const auto& link : p->links) {
                auto target = polygons.find(link.poly_ref);
                if (target != polygons.end() && !target->second->poly_type && link.poly_ref != ref)
                    baked.neighbors.emplace_back(ref, link.poly_ref);
            }
        }
        auto& links = baked.neighbors;
        std::sort(links.begin(), links.end());
        links.erase(std::unique(links.begin(), links.end()), links.end());
        for (auto [from, to] : links) {
            if (from > to && adjacent(baked, to, from))
                continue;
            for (size_t i : faces[from])
                for (size_t j : faces[to])
                    pairs.push_back(std::minmax(i, j));
        }
        std::sort(pairs.begin(), pairs.end());

        // Ground links delimit accessible edge intervals in the source bake XY
        // plane. Detail sampling may put the two sides at different heights.
        auto clip_link = [&](size_t i, size_t j, Vec3& l, Vec3& r) {
            const auto& a = graph.faces[i];
            const auto& b = graph.faces[j];
            if (a.poly_ref == b.poly_ref)
                return true;
            auto it = polygons.find(a.poly_ref);
            if (it == polygons.end())
                return false;
            Vec3 ll = l, rr = r;
            Vec3 delta = rr - ll;
            Vec3 lp = ll, rp = rr;
            lp.z = rp.z = 0;
            for (const auto& link : it->second->links)
                if (link.poly_ref == b.poly_ref) {
                    Vec3 x = vector(link.left), y = vector(link.right);
                    x.z = y.z = 0;
                    Vec3 lo, hi;
                    if (!overlap(lp, rp, x, y, lo, hi))
                        continue;
                    double denom = (rp - lp).dot(rp - lp);
                    double t0 = (lo - lp).dot(rp - lp) / denom, t1 = (hi - lp).dot(rp - lp) / denom;
                    l = ll + delta * t0;
                    r = ll + delta * t1;
                    return true;
                }
            return false;
        };

        for (const auto& pair : pairs) {
            shared_edges(graph.faces[pair.first], graph.faces[pair.second], [&graph, &clip_link, pair](Vec3 l, Vec3 r) {
                const auto [i, j] = pair;
                Vec3 p = l, q = r;
                if (clip_link(i, j, p, q))
                    join(graph, i, j, p, q, false);
                if (clip_link(j, i, l, r))
                    join(graph, j, i, l, r, false);
            });
        }

        // Defer appending step faces to keep native vertex references stable.
        std::vector<SurfaceFace> risers;
        for (auto [i, j] : pairs) {
            const auto& a = graph.faces[i];
            const auto& b = graph.faces[j];
            if (a.poly_ref == b.poly_ref)
                continue;
            bool ab = adjacent(baked, a.poly_ref, b.poly_ref), ba = adjacent(baked, b.poly_ref, a.poly_ref);
            for (size_t x = 0; x < a.vertices.size(); ++x)
                for (size_t y = 0; y < b.vertices.size(); ++y) {
                    Vec3 aa = a.vertices[x], az = a.vertices[(x + 1) % a.vertices.size()];
                    Vec3 bb = b.vertices[y], bz = b.vertices[(y + 1) % b.vertices.size()];
                    Vec3 ap = aa, aq = az, bp = bb, bq = bz;
                    ap.z = aq.z = bp.z = bq.z = 0;
                    Vec3 l, r;
                    if (!overlap(ap, aq, bp, bq, l, r))
                        continue;
                    auto at = [&](Vec3 p, Vec3 q, Vec3 pp, Vec3 qq, Vec3 v) {
                        return p + (q - p) * ((v - pp).dot(qq - pp) / (qq - pp).dot(qq - pp));
                    };
                    Vec3 a0 = at(aa, az, ap, aq, l), a1 = at(aa, az, ap, aq, r);
                    if (!(ab ? clip_link(i, j, a0, a1) : clip_link(j, i, a0, a1)))
                        continue;
                    l = a0;
                    r = a1;
                    l.z = r.z = 0;
                    Vec3 b0 = at(bb, bz, bp, bq, l), b1 = at(bb, bz, bp, bq, r);
                    double d0 = (a0 - b0).norm(), d1 = (a1 - b1).norm();
                    if (std::max(d0, d1) < eps)
                        continue;
                    if (std::max(d0, d1) > mesh.walkable_climb + eps) {
                        tc_log_warn("[SurfaceGraph] native detail boundary exceeds walkable climb");
                        continue;
                    }
                    // A crossing pair would require splitting the interval at its zero.
                    if ((a0 - b0).dot(a1 - b1) < -eps * eps) {
                        tc_log_warn("[SurfaceGraph] crossing detail boundaries require rebake");
                        continue;
                    }
                    SurfaceFace riser = a;
                    riser.vertices = {a0, a1, b1, b0};
                    std::vector<Vec3> clean;
                    for (auto v : riser.vertices)
                        if (clean.empty() || (v - clean.back()).norm() > eps)
                            clean.push_back(v);
                    if (clean.size() > 1 && (clean.front() - clean.back()).norm() < eps)
                        clean.pop_back();
                    if (clean.size() < 3)
                        continue;
                    riser.vertices = std::move(clean);

                    size_t id = graph.faces.size() + risers.size();
                    risers.push_back(std::move(riser));
                    if (ab) {
                        join(graph, i, id, a0, a1, false);
                        join(graph, id, j, b0, b1, false);
                    }
                    if (ba) {
                        join(graph, j, id, b0, b1, false);
                        join(graph, id, i, a0, a1, false);
                    }
                }
        }

        for (auto& riser : risers)
            graph.faces.push_back(std::move(riser));
        // Typed transitions keep their attachment positions and directionality.
        for (const auto& [key, p] : polygons)
            for (const auto& link : p->links) {
                auto target = polygons.find(link.poly_ref);
                if (target == polygons.end() || (!p->poly_type && !target->second->poly_type))
                    continue;
                Vec3 point = vector(link.left);
                Vec3 endpoint = vector(link.target_left);
                auto pick = [&](uint64_t k, Vec3 v) {
                    size_t best = faces[k].front();
                    double distance = 1e100;
                    for (size_t f : faces[k]) {
                        double d = (closest_surface_point(graph.faces[f], v) - v).norm();
                        if (d < distance) {
                            distance = d;
                            best = f;
                        }
                    }
                    return best;
                };
                if (faces[key].empty() || faces[target->first].empty())
                    continue;
                size_t from = pick(key, point), to = pick(target->first, endpoint);
                if ((point - endpoint).norm() > eps) {
                    SurfaceFace bridge = graph.faces[p->poly_type ? from : to];
                    bridge.vertices = {point, endpoint};
                    size_t mid = graph.faces.size();
                    graph.faces.push_back(std::move(bridge));
                    join(graph, from, mid, point, point, false);
                    join(graph, mid, to, endpoint, endpoint, false);
                } else
                    join(graph, from, to, point, point, false);
            }
        graph.index();

        baked.boundaries = boundaries(graph);
        return baked;
    }

    SurfaceGraph stitch_surface_graph(const std::vector<SurfaceInstance>& sources,
                                      const std::vector<SurfaceGraphSeam>& seams) {
        SurfaceGraph graph;
        std::vector<SurfaceBoundary> edges;
        for (size_t s = 0; s < sources.size(); ++s) {
            const auto& src = sources[s];
            if (!src.baked)
                continue;
            const size_t base = graph.faces.size();
            for (auto face : src.baked->graph.faces) {
                face.surface = s;
                face.generation = src.generation;
                for (auto& point : face.vertices)
                    point = src.frame.transform_point(point);
                graph.faces.push_back(std::move(face));
            }
            for (const auto& p : src.baked->graph.portals)
                join(graph,
                     base + p.from,
                     base + p.to,
                     src.frame.transform_point(p.a),
                     src.frame.transform_point(p.b),
                     false);
            if (!seams.empty())
                for (const auto& e : src.baked->boundaries)
                    edges.push_back({base + e.face, src.frame.transform_point(e.a), src.frame.transform_point(e.b)});
        }
        size_t native_count = graph.faces.size();
        for (const auto& seam : seams) {
            if (seam.from >= sources.size() || seam.to >= sources.size() || !std::isfinite(seam.max_extension) ||
                seam.max_extension < 0) {
                tc_log_warn("[SurfaceGraph] invalid seam declaration");
                continue;
            }
            std::vector<SurfaceBoundary> aa, bb;
            for (const auto& edge : edges) {
                SurfaceBoundary selected;
                if (graph.faces[edge.face].surface == seam.from &&
                    select_boundary(edge, seam.start_a, seam.start_b, seam.max_extension, selected))
                    aa.push_back(selected);
                if (graph.faces[edge.face].surface == seam.to &&
                    select_boundary(edge, seam.end_a, seam.end_b, seam.max_extension, selected))
                    bb.push_back(selected);
            }
            size_t accepted = 0;
            std::string reason = "no matching open boundary intervals";
            for (const auto& a : aa)
                for (const auto& b : bb) {
                    const auto& fa = graph.faces[a.face];
                    const auto& fb = graph.faces[b.face];
                    auto geo = extend_surface_seam(
                        {a.a, a.b, normal(fa), center(fa), b.a, b.b, normal(fb), center(fb), seam.max_extension, eps});
                    if (!geo.success) {
                        reason = geo.error;
                        continue;
                    }
                    size_t af = add_strip(graph, a.face, geo.source_a0, geo.source_a1, geo.edge0, geo.edge1);
                    size_t bf = add_strip(graph, b.face, geo.source_b0, geo.source_b1, geo.edge0, geo.edge1);
                    join(graph, af, bf, geo.edge0, geo.edge1, seam.bidirectional);
                    ++accepted;
                }
            if (!accepted)
                tc_log_warn("[SurfaceGraph] seam %zu -> %zu rejected: %s", seam.from, seam.to, reason.c_str());
        }
        // Neighbouring extension strips share lateral boundaries as well.
        for (size_t i = native_count; i < graph.faces.size(); ++i)
            for (size_t j = i + 1; j < graph.faces.size(); ++j) {
                const auto& a = graph.faces[i];
                const auto& b = graph.faces[j];
                if (a.surface != b.surface)
                    continue;
                const auto& baked = *sources[a.surface].baked;
                bool ab = adjacent(baked, a.poly_ref, b.poly_ref), ba = adjacent(baked, b.poly_ref, a.poly_ref);
                if (ab || ba)
                    shared_edges(a, b, [&](Vec3 l, Vec3 r) {
                        if (ab)
                            join(graph, i, j, l, r, false);
                        if (ba)
                            join(graph, j, i, l, r, false);
                    });
            }
        graph.index();
        return graph;
    }

    SurfaceGraph build_surface_graph(const std::vector<SurfaceGraphSource>& sources,
                                     const std::vector<SurfaceGraphSeam>& seams) {
        std::vector<SurfaceInstance> instances;
        for (const auto& src : sources) {
            if (src.mesh)
                instances.push_back({std::make_shared<BakedSurfaceGraph>(bake_surface_graph(*src.mesh)),
                                     src.frame,
                                     src.mesh->generation});
            else
                instances.push_back({nullptr, src.frame, 0});
        }
        return stitch_surface_graph(instances, seams);
    }
} // namespace termin

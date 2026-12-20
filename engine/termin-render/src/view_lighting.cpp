#include <termin/render/view_lighting.hpp>
#include "shadow_atlas_planner.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace termin {
    namespace {
        struct Plane {
            Vec3 n;
            double offset;
        };

        // sign * (row(axis) - split * row(w)) >= 0. For the perspective
        // depth slices the split is in eye space, so subtract a constant.
        Plane boundary(const Mat44& vp, int axis, double split) {
            auto coeff = [&](int c) {
                return vp(c, axis) - split * (axis == 3 ? double(c == 3) : vp(c, 3));
            };
            return {{coeff(0), coeff(1), coeff(2)}, coeff(3)};
        }

        double dot(const Vec3& a, const Vec3& b) {
            return a.x * b.x + a.y * b.y + a.z * b.z;
        }

        struct Volume {
            const Light& light;
            Vec3 axis{};
            double cosine = -1, sine = 0;

            explicit Volume(const Light& l)
                : light(l) {
                if (l.type == LightType::Spot && l.direction.try_normalized(axis, 1e-8)) {
                    cosine = std::cos(l.outer_angle);
                    sine = std::sin(l.outer_angle);
                }
            }

            // Support of the sphere intersected with the spot cone. The apex
            // belongs to the volume even when the entire beam faces away.
            bool intersects(const Plane& p, double sign) const {
                if (light.type == LightType::Directional)
                    return true;
                const double len = std::sqrt(dot(p.n, p.n));
                const double d = sign * (dot(p.n, light.position) + p.offset);
                if (len == 0 || d >= -1e-5 * len)
                    return true;
                double reach = 1;
                if (cosine > -1) {
                    const double a = sign * dot(axis, p.n) / len;
                    if (a < cosine)
                        reach = a * cosine + std::sqrt(std::max(0., 1 - a * a)) * sine;
                }
                if (!light.range || *light.range <= 0)
                    return reach >= -1e-6;
                return d + len * (std::max(0., reach) * *light.range + 1e-5 * (1 + *light.range)) >= 0;
            }
        };

        struct Frustum {
            std::array<Plane, 6> sides;
            Vec3 eye;
            explicit Frustum(const RenderCamera& camera)
                : eye(camera.position) {
                const auto vp = camera.projection * camera.view;
                sides = {boundary(vp, 0, -1),
                         boundary(vp, 0, 1),
                         boundary(vp, 1, -1),
                         boundary(vp, 1, 1),
                         boundary(vp, 2, 0),
                         boundary(vp, 2, 1)};
            }
            bool intersects(const Volume& v) const {
                for (int i = 0; i < 6; ++i)
                    if (!v.intersects(sides[i], i % 2 ? -1 : 1))
                        return false;
                return true;
            }
        };

        struct Band {
            int begin, end;
        };

        template <size_t N> Band bounds(const Volume& v, const std::array<Plane, N>& splits) {
            Band b{0, int(N) + 1};
            for (int i = 0; i < int(N); ++i) {
                if (!v.intersects(splits[i], -1))
                    b.begin = i + 1;
                if (!v.intersects(splits[i], 1)) {
                    b.end = i + 1;
                    break;
                }
            }
            return b;
        }

        void build_clusters(ViewLighting& plan, const RenderCamera& camera) {
            using Grid = LightClusters;
            auto& g = plan.clusters;
            const auto vp = camera.projection * camera.view;
            const bool perspective = camera.projection(3, 3) == 0;
            const double n = camera.near_clip, f = camera.far_clip;
            if (perspective && !(f > n && n > 0))
                return;
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    g.clip[r][c] = float(vp(c, r));
            g.enabled = 1;
            g.perspective = perspective ? 1.f : 0.f;
            g.depth_scale = perspective ? float(Grid::z / std::log2(f / n)) : float(Grid::z);
            g.depth_offset = perspective ? float(-std::log2(n) * g.depth_scale) : 0;
            std::array<Plane, Grid::x - 1> xs;
            std::array<Plane, Grid::y - 1> ys;
            std::array<Plane, Grid::z - 1> zs;
            for (int i = 1; i < Grid::x; ++i)
                xs[i - 1] = boundary(vp, 0, 2. * i / Grid::x - 1);
            for (int i = 1; i < Grid::y; ++i)
                ys[i - 1] = boundary(vp, 1, 2. * i / Grid::y - 1);
            for (int i = 1; i < Grid::z; ++i) {
                const double t = double(i) / Grid::z;
                zs[i - 1] = perspective ? boundary(vp, 3, n * std::pow(f / n, t)) : boundary(vp, 2, t);
            }
            for (size_t i = 0; i < plan.lights.size(); ++i) {
                const Volume volume(plan.lights[i]);
                const auto bx = bounds(volume, xs), by = bounds(volume, ys), bz = bounds(volume, zs);
                for (int z = bz.begin; z < bz.end; ++z)
                    for (int y = by.begin; y < by.end; ++y)
                        for (int x = bx.begin; x < bx.end; ++x)
                            g.words[((z * Grid::y + y) * Grid::x + x) * 2 + i / 32] |= 1u << (i % 32);
            }
        }

        uint64_t identity(const Light& light) {
            if (light.stable_id)
                return light.stable_id;
            // Procedural callers can supply lights without a scene component.
            uint64_t id = uint64_t(light.type) + 1;
            for (char c : light.name)
                id = (id ^ uint8_t(c)) * 1099511628211ull;
            for (double v : {light.position.x,
                             light.position.y,
                             light.position.z,
                             light.direction.x,
                             light.direction.y,
                             light.direction.z,
                             light.color.x,
                             light.color.y,
                             light.color.z,
                             light.range.value_or(0),
                             light.outer_angle,
                             light.intensity,
                             double(light.shadows.enabled)})
                id = (id ^ std::bit_cast<uint64_t>(v)) * 1099511628211ull;
            return id;
        }

        struct Candidate {
            size_t source;
            uint64_t id;
            double rank, shadow_rank;
            bool sun;
            int cost;
        };

        double bonus(const std::vector<uint64_t>& last, uint64_t id) {
            return std::find(last.begin(), last.end(), id) != last.end() ? 1.15 : 1.;
        }
    } // namespace

    void ContactShadowCollector::add(Vec3 start, Vec3 end, double radius) {
        const Vec3 center = (start + end) * 0.5;
        const double half = (end - start).norm() * 0.5;
        if (!(float(radius) > 0) || !std::isfinite(float(2 * radius)) ||
            !std::isfinite(float(center.norm() + half))) return;
        // A sole must not reach down to the next stair tread. A lifted
        // contact spreads to at most 1.5 times its original radius.
        const double height = std::min(0.15, radius * 1.2);
        const double reach = half + 2.0 * radius;
        double distance = std::numeric_limits<double>::infinity();
        auto consider = [&](const RenderCamera& camera) {
            const Frustum frustum(camera);
            for (int i = 0; i < 6; ++i) {
                const auto& p = frustum.sides[i];
                if ((i % 2 ? -1 : 1) * (dot(p.n, center) + p.offset) < -reach * p.n.norm()) return;
            }
            distance = std::min(distance, (center - camera.position).norm());
        };
        if (view_.primary) consider(*view_.primary);
        if (view_.stereo) {
            consider(view_.stereo->left);
            consider(view_.stereo->right);
        }
        if (!view_.primary && !view_.stereo) distance = 0;
        if (!std::isfinite(distance)) return;
        const ContactShadows::Segment segment{start.to_float(), float(radius), end.to_float(), float(height)};
        // One skeleton can drive several renderers (boots, clothing, body).
        for (size_t i = 0; i < count_; ++i) {
            const auto& s = segments_[i];
            if (s.start.x == segment.start.x && s.start.y == segment.start.y && s.start.z == segment.start.z &&
                s.end.x == segment.end.x && s.end.y == segment.end.y && s.end.z == segment.end.z) {
                if (segment.radius > s.radius) segments_[i] = segment;
                return;
            }
        }
        size_t slot = count_;
        if (count_ == segments_.size()) {
            slot = std::max_element(distances_.begin(), distances_.end()) - distances_.begin();
            if (distance >= distances_[slot]) return;
        } else {
            ++count_;
        }
        segments_[slot] = segment;
        distances_[slot] = distance;
    }

    void ContactShadowCollector::finish(ContactShadows& output) const {
        output = {};
        std::copy_n(segments_.begin(), count_, output.segments.begin());
        for (size_t i = 0; i < count_; ++i) {
            const auto& s = segments_[i];
            const float reach = 1.5f * s.radius;
            // Each axis repeats after eight cells. Exact world-space tests
            // reject hash collisions, including objects on other floors.
            auto cells = [reach](float a, float b) {
                const double first = std::floor(double(std::min(a, b)) - reach);
                const double last = std::floor(double(std::max(a, b)) + reach);
                return std::pair{int(std::fmod(first, 8.0)), int(std::min(8.0, last - first + 1))};
            };
            const auto [x, w] = cells(s.start.x, s.end.x);
            const auto [y, h] = cells(s.start.y, s.end.y);
            for (int j = 0; j < h; ++j)
                for (int k = 0; k < w; ++k)
                    output.masks[((y + j) & 7) * 8 + ((x + k) & 7)] |= 1u << i;
        }
    }

    ViewLightHistory& ViewLightCache::get(uint64_t scene, uint64_t view, const std::string& name) {
        for (auto& e : entries_)
            if (e.scene == scene && e.view == view && e.name == name) {
                e.stamp = ++stamp_;
                return e.history;
            }
        Entry entry{scene, view, name, {}, ++stamp_};
        if (entries_.size() < 64)
            return entries_.emplace_back(std::move(entry)).history;
        auto oldest = std::min_element(
            entries_.begin(), entries_.end(), [](const auto& a, const auto& b) { return a.stamp < b.stamp; });
        *oldest = std::move(entry);
        return oldest->history;
    }

    void ViewLightCache::clear_scene(uint64_t scene) {
        std::erase_if(entries_, [scene](const Entry& e) { return e.scene == scene; });
    }

    ViewLighting plan_view_lighting(std::span<const Light> candidates,
                                    const RenderViewState& view,
                                    bool clustered,
                                    size_t map_budget,
                                    ViewLightHistory& history, ShadowAtlasConfig atlas_config) {
        ViewLighting plan;
        plan.texture_budget = std::min(map_budget, view_shadow_limit);
        ShadowAtlasPlanner atlas(atlas_config, view, history.atlas, plan.atlas);
        plan.map_budget = atlas.enabled() ? shadow_projection_limit : plan.texture_budget;
        const size_t limit = clustered ? clustered_light_count : limited_light_count;
        std::array<std::optional<Frustum>, 3> frusta;
        if (view.primary)
            frusta[0].emplace(*view.primary);
        if (view.stereo) {
            frusta[1].emplace(view.stereo->left);
            frusta[2].emplace(view.stereo->right);
        }
        std::vector<Candidate> ranked;
        ranked.reserve(candidates.size());
        plan.decisions.reserve(candidates.size());
        for (size_t i = 0; i < candidates.size(); ++i) {
            const auto& l = candidates[i];
            const uint64_t id = identity(l);
            const bool sun = l.type == LightType::Directional;
            const Volume volume(l);
            double distance2 = 0;
            if (!sun && (view.primary || view.stereo)) {
                distance2 = std::numeric_limits<double>::infinity();
                for (const auto& f : frusta) {
                    if (!f || !f->intersects(volume))
                        continue;
                    const auto delta = l.position - f->eye;
                    distance2 = std::min(distance2, dot(delta, delta));
                }
                if (!std::isfinite(distance2)) {
                    ++plan.outside;
                    plan.decisions.push_back({id, LightDecision::Outside});
                    continue;
                }
            }
            const auto& a = l.attenuation;
            const double r = l.range.value_or(0);
            const double coverage = r > 0 ? r * r / (r * r + distance2) : 1.;
            double score = l.intensity * std::max({l.color.x, l.color.y, l.color.z}) * coverage;
            if (!sun)
                score /= std::max(1e-6, a.constant + a.linear * std::sqrt(distance2) + a.quadratic * distance2);
            if (!std::isfinite(score))
                score = 0;
            const int cost = !l.shadows.enabled           ? 0
                             : sun                        ? std::clamp(l.shadows.cascade_count, 1, 4)
                             : l.type == LightType::Point ? 6
                                                          : 1;
            ranked.push_back({i,
                              id,
                              score * bonus(history.direct, id),
                              score * bonus(history.shadow, id) / std::max(cost, 1),
                              sun,
                              cost});
        }
        std::sort(ranked.begin(), ranked.end(), [](const Candidate& a, const Candidate& b) {
            if (a.sun != b.sun)
                return a.sun;
            return a.rank != b.rank ? a.rank > b.rank : a.id < b.id;
        });
        history.direct.clear();
        history.shadow.clear();
        size_t selected = 0;
        // Assign maps within the direct shortlist. If a lamp cannot get all
        // its faces, backfill its slot from the next batch without wasting maps.
        for (size_t first = 0; first < ranked.size();) {
            const auto count = std::min(limit - selected, ranked.size() - first);
            if (!count) {
                plan.light_limit = ranked.size() - first;
                for (; first < ranked.size(); ++first)
                    plan.decisions.push_back({ranked[first].id, LightDecision::LightLimit});
                break;
            }
            std::sort(
                ranked.begin() + first, ranked.begin() + first + count, [](const Candidate& a, const Candidate& b) {
                    if (a.sun != b.sun)
                        return a.sun;
                    return a.shadow_rank != b.shadow_rank ? a.shadow_rank > b.shadow_rank : a.id < b.id;
                });
            for (const auto& c : std::span(ranked).subspan(first, count)) {
                const int available = int(plan.map_budget - plan.maps);
                const int bindings = int(plan.texture_budget - plan.textures);
                const bool local_tile = atlas.enabled() && !c.sun && c.cost;
                const int needed = local_tile ? int(plan.atlas.tiles.empty()) : c.cost;
                auto refusal = LightDecision::Selected;
                if (!c.sun && c.cost > available)
                    refusal = LightDecision::ShadowLimit;
                else if (!c.sun && needed > bindings)
                    refusal = LightDecision::BindingLimit;
                else if (local_tile && !atlas.place(candidates[c.source], c.id, c.cost))
                    refusal = LightDecision::AtlasFull;
                if (refusal != LightDecision::Selected) {
                    plan.decisions.push_back({c.id, refusal});
                    ++plan.shadow_limit;
                    continue;
                }
                const int maps = std::min({available, c.cost, local_tile ? c.cost : bindings});
                plan.textures += local_tile ? needed : maps;
                plan.maps += maps;
                ++selected;
                plan.decisions.push_back({c.id, LightDecision::Selected, int(c.source), maps});
                history.direct.push_back(c.id);
                if (maps)
                    history.shadow.push_back(c.id);
            }
            first += count;
        }
        // Keep indices fixed when two visible lights exchange rank. Until
        // this point the decision index names the source, not a GPU slot.
        std::sort(
            plan.decisions.begin(), plan.decisions.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
        plan.lights.reserve(selected);
        for (auto& d : plan.decisions) {
            if (d.decision != LightDecision::Selected)
                continue;
            auto& light = plan.lights.emplace_back(candidates[d.index]);
            d.index = int(plan.lights.size() - 1);
            light.stable_id = d.id;
            if (light.type == LightType::Directional && light.shadows.enabled) {
                light.shadows.enabled = d.maps > 0;
                light.shadows.cascade_count = std::max(1, d.maps);
            }
        }
        for (const auto& tile : history.atlas.tiles)
            if (!tile.face && !plan.atlas.find(tile.id)) ++plan.evictions;
        plan.atlas_changed = history.atlas.tiles != plan.atlas.tiles;
        history.atlas = plan.atlas;
        // Stereo shares the list, but a single eye's masks would lose lights
        // at the other eye's boundaries. Use the complete list in that case.
        if (clustered && view.primary && !view.stereo && plan.lights.size() > limited_light_count)
            build_clusters(plan, *view.primary);
        return plan;
    }

} // namespace termin

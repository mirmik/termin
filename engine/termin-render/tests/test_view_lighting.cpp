#include <termin/render/view_lighting.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>

using namespace termin;

namespace {
    void check(bool ok, const char* message) {
        if (!ok) {
            std::fprintf(stderr, "%s\n", message);
            std::abort();
        }
    }

    Light lamp(uint64_t id, Vec3 position, double range = 1) {
        Light l;
        l.stable_id = id;
        l.type = LightType::Point;
        l.position = position;
        l.range = range;
        return l;
    }

    bool has(const ViewLighting& p, uint64_t id) {
        return std::ranges::any_of(p.lights, [id](const Light& l) { return l.stable_id == id; });
    }

    void contacts() {
        RenderViewState view;
        ContactShadowCollector collector(view);
        ContactShadows shadows;
        collector.add({-0.01, 0, 0}, {-0.01, 0.15, 0}, 0.18);
        collector.add({-0.01, 0, 0}, {-0.01, 0.15, 0}, 0.18);
        collector.add({0.5, 0, 0}, {0.5, 0, 0}, 0);
        collector.finish(shadows);
        check(collector.size() == 1, "duplicate renderer or zero-radius support");
        check(shadows.masks[7] == 1 && shadows.masks[0] == 1 && shadows.masks[63] == 1 &&
              shadows.masks[1] == 0, "contact lost across negative world-cell boundary");
        view.primary.emplace();
        ContactShadowCollector crowded(view);
        crowded.add({20, 0, 0}, {20, 0, 0}, 0.1);
        check(crowded.size() == 0, "offscreen contact took a slot");
        for (int i = 40; i >= 1; --i) {
            const Vec3 point{0.02 * i, 0, 0.1};
            crowded.add(point, point, 0.1);
        }
        crowded.finish(shadows);
        check(crowded.size() == 32 && shadows.masks[0] == UINT32_MAX, "lost a contact mask bit");
        for (auto& s : shadows.segments) check(s.start.x <= 0.641f, "nearby contact was evicted");
        ContactShadowCollector(view).finish(shadows);
        check(!shadows.masks[0] && shadows.segments[0].radius == 0, "stale contact after removal");
    }

    void rooms() {
        RenderViewState view;
        auto& camera = view.primary.emplace();
        std::vector<Light> lights(1);
        lights.front().stable_id = 1;
        ViewLightCache cache;
        for (int room = 0; room < 2; ++room)
            for (int i = 0; i < 10; ++i)
                lights.push_back(lamp(10 * room + 2 + i, {10. * room, 0, 0.5}));
        for (int step = 0; step < 6; ++step) {
            const int room = step % 2;
            camera.position.x = room * 10 + (step > 1 ? 0.001 : 0);
            camera.view(3, 0) = -camera.position.x;
            auto& history = cache.get(1, room, "main");
            const auto plan = plan_view_lighting(lights, view, false, 16, history);
            check(plan.lights.size() == 8 && plan.light_limit == 3 && plan.outside == 10 + step, "limited budget");
            check(has(plan, 1) && has(plan, room * 10 + 2) && !has(plan, room * 10 + 9), "stable room selection");
            std::reverse(lights.begin(), lights.end());
            lights.push_back(lamp(100 + step, {300, 10, 0}));
            for (auto& l : lights)
                if (l.stable_id == room * 10 + 9)
                    l.intensity = 1.05;
        }
        check(cache.get(2, 1, "main").direct.empty(), "new scene inherited view history");
        cache.clear_scene(1);
        check(cache.get(1, 0, "main").direct.empty(), "detached scene kept history");
        camera = {};
        auto spot = lamp(80, {2, 0, 0.5}, 2);
        spot.type = LightType::Spot;
        spot.direction = {1, 0, 0};
        auto inward = spot;
        inward.stable_id = 81;
        inward.direction.x = -1;
        const std::array edge{spot, inward, lamp(82, {2, 0, 0.5}, 1.1), lamp(83, {99, 99, 99}, 0)};
        ViewLightHistory history;
        auto plan = plan_view_lighting(edge, view, false, 16, history);
        check(!has(plan, 80) && has(plan, 81) && has(plan, 82) && has(plan, 83), "offscreen influence");
        check(plan_view_lighting({}, view, true, 16, history).lights.empty(), "empty scene");
    }

    void budgets() {
        std::vector<Light> lights;
        for (int i = 0; i < 6; ++i) {
            auto& l = lights.emplace_back(lamp(i + 1, {0, 0, 0.5}));
            l.shadows.enabled = i != 5;
        }
        lights[0].type = LightType::Directional;
        lights[0].shadows.cascade_count = 3;
        lights[1].type = LightType::Spot;
        ViewLightHistory history;
        RenderViewState view;
        view.primary.emplace();
        for (int budget : {16, 8, 1, 16}) {
            auto plan = plan_view_lighting(lights, view, true, budget, history);
            check(plan.maps == (budget == 8 ? 4 : budget), "map accounting");
            check(has(plan, 1) && has(plan, 6) && !has(plan, 5), "unshadowed or blocked light");
            check(has(plan, 2) == (budget > 1) && has(plan, 3) == (budget == 16) && has(plan, 4) == (budget == 16),
                  "atomic cube/spot and budget recovery");
            for (const auto& d : plan.decisions)
                if (d.index >= 0)
                    check(plan.lights[d.index].stable_id == d.id, "shadow index mismatch");
            std::reverse(lights.begin(), lights.end());
        }
        for (auto& l : lights)
            if (l.stable_id == 5)
                l.intensity = 1.06;
        check(!has(plan_view_lighting(lights, view, true, 16, history), 5), "shadow selection flicker");
        for (auto& l : lights)
            if (l.stable_id == 5)
                l.intensity = 2;
        check(has(plan_view_lighting(lights, view, true, 16, history), 5), "stronger shadow never selected");
    }

    void atlas() {
        RenderViewState view;
        auto& camera = view.primary.emplace();
        camera.projection = Mat44::perspective(M_PI / 2, 1, 0.1, 100);
        std::vector<Light> lights;
        auto& sun = lights.emplace_back();
        sun.stable_id = 1;
        sun.shadows.enabled = true;
        sun.shadows.cascade_count = 3;
        for (int i = 0; i < 23; ++i) {
            auto& l = lights.emplace_back(lamp(i + 2, {0, 10, 0}, 3));
            l.shadows.enabled = true;
            l.shadows.map_resolution = 1024;
        }
        ViewLightHistory history;
        ShadowAtlasConfig config{540, 540, 4096};
        auto plan = plan_view_lighting(lights, view, true, 16, history, config);
        check(plan.maps == 123 && plan.textures == 4 && plan.shadow_limit == 3, "projection and texture limits");
        check(plan.atlas.tiles.size() == 120 && plan.atlas.find(2)->size == 256, "projected resolution");
        for (const auto& a : plan.atlas.tiles) {
            check(a.x >= 4 && a.y >= 4 && a.x + a.resolution + 4 <= plan.atlas.width &&
                  a.y + a.resolution + 4 <= plan.atlas.height, "tile guard");
            for (const auto& b : plan.atlas.tiles)
                if (&a != &b)
                    check(a.x + a.size <= b.x || b.x + b.size <= a.x ||
                          a.y + a.size <= b.y || b.y + b.size <= a.y, "overlapping tiles");
        }
        std::reverse(lights.begin(), lights.end());
        config.height = config.width = 400;
        auto steady = plan_view_lighting(lights, view, true, 16, history, config);
        check(steady.atlas.tiles == plan.atlas.tiles && !steady.atlas_changed, "unstable atlas at resolution boundary");
        config.height = config.width = 250;
        auto small = plan_view_lighting(lights, view, true, 16, history, config);
        check(small.atlas.find(2)->size == 128 && small.atlas.width == 4096 && small.atlas.height == 512, "downscale atlas");
        config.max_size = 512;
        auto full = plan_view_lighting(lights, view, true, 16, history, config);
        check(full.atlas.tiles.size() == 12 && full.evictions == 18 && full.shadow_limit == 21, "atomic eviction");
        check(full.atlas.occupied == 12 * 128 * 128, "failed cube reserved space");
        auto reuse = plan_view_lighting({}, view, true, 16, history, config);
        check(reuse.atlas.width == 0 && reuse.evictions == 2, "atlas release");
        std::array pair{lights.back(), lights.front()};
        auto blocked = plan_view_lighting(pair, view, true, 3, history, config);
        check(blocked.maps == 3 && blocked.shadow_limit == 1 && blocked.textures == 3, "sun binding priority");
        auto restored = plan_view_lighting(pair, view, true, 4, history, config);
        check(restored.maps == 9 && restored.textures == 4 && restored.atlas.tiles.size() == 6, "atlas reuse");
        pair[1].type = LightType::Spot;
        pair[1].shadows.map_resolution = 64;
        check(plan_view_lighting(pair, view, true, 4, history, config).atlas.tiles.at(0).resolution == 64,
              "author resolution cap");
    }

    void doorway() {
        // Both point lights reach the doorway. Only one cube fits alongside
        // the sun. Reversing enumeration every frame must not change its owner.
        auto sun = Light{};
        sun.stable_id = 1;
        sun.shadows.cascade_count = 2;
        std::array lights{sun, lamp(2, {-2, 0, 0.5}, 3), lamp(3, {2, 0, 0.5}, 3)};
        for (auto& l : lights)
            l.shadows.enabled = true;
        RenderViewState view;
        auto& camera = view.primary.emplace();
        ViewLightHistory history;
        uint64_t owner = 0;
        int switches = 0;
        auto step = [&](double x) {
            camera.position.x = x;
            camera.view(3, 0) = -x;
            std::reverse(lights.begin(), lights.end());
            auto plan = plan_view_lighting(lights, view, false, 8, history);
            check(plan.maps == 8 && plan.shadow_limit == 1 && plan.lights.size() == 2, "doorway budget");
            const auto& selected = plan.lights[1];
            check(selected.shadows.enabled && selected.type == LightType::Point, "unshadowed doorway light");
            if (owner && owner != selected.stable_id)
                ++switches;
            owner = selected.stable_id;
        };
        for (int direction : {1, -1}) {
            for (int i = -100; i <= 100; ++i) {
                step(direction * i / 100.);
                if (i == 0) {
                    const auto previous = owner;
                    for (int k = 0; k < 10; ++k)
                        step(k % 2 ? 0.02 : -0.02);
                    check(owner == previous, "doorway jitter changed shadow owner");
                }
            }
            check(owner == (direction > 0 ? 3u : 2u), "doorway light did not recover");
        }
        check(switches == 2, "shadow flicker during doorway crossing");
    }

    void clusters(bool perspective, int count) {
        RenderViewState view;
        auto& camera = view.primary.emplace();
        camera.near_clip = 0.1;
        camera.far_clip = 32;
        camera.projection =
            perspective ? Mat44::perspective(M_PI / 2, 1, 0.1, 32) : Mat44::orthographic(-8, 8, -8, 8, 0.1, 32);
        std::mt19937 rng(3921);
        std::uniform_real_distribution<double> random(-1, 1);
        std::vector<Light> lights(1);
        lights[0].stable_id = 1;
        lights.push_back(lamp(2, {0, 0, 0}, 0));
        for (int i = 2; i < count; ++i) {
            auto& l = lights.emplace_back(lamp(i + 1, {random(rng) * 7, 8 + random(rng) * 7, random(rng) * 7}, 7));
            if (i % 3 == 0) {
                l.type = LightType::Spot;
                l.direction = Vec3{random(rng), random(rng), random(rng)}.normalized();
            }
        }
        ViewLightHistory history;
        auto plan = plan_view_lighting(lights, view, true, 16, history);
        const auto& g = plan.clusters;
        const int visible = count - int(plan.outside);
        check(g.enabled && plan.lights.size() == std::min(visible, 64) &&
                  plan.light_limit == size_t(std::max(visible - 64, 0)),
              "cluster capacity");
        for (int i = 0; i < 6000; ++i) {
            const double u = i < 13 ? i / 6. - 1 : random(rng);
            const double v = i < 9 ? i / 4. - 1 : random(rng);
            const double t = i < 13 ? i / 12. : (random(rng) + 1) / 2;
            const double d = perspective ? 0.1 * std::pow(320., t) : 0.1 + 31.9 * t;
            const double scale = perspective ? d : 8;
            const Vec3 point{u * scale, d, -v * scale};
            const int cell =
                (std::min(11, int(t * 12)) * 8 + std::min(7, int((1 + v) * 4))) * 12 + std::min(11, int((1 + u) * 6));
            for (const auto& light : lights)
                if (light.sample(point).attenuation > 0 && !plan.light_limit)
                    check(has(plan, light.stable_id), "lost contributing lamp during view culling");
            for (size_t j = 0; j < plan.lights.size(); ++j)
                if (plan.lights[j].sample(point).attenuation > 0)
                    check(g.words[cell * 2 + j / 32] & (1u << (j % 32)), "lost contributing lamp in cluster");
        }
        int lo = 64, hi = 0, sum = 0;
        for (size_t i = 0; i < g.words.size(); i += 2) {
            const int n = std::popcount(g.words[i]) + std::popcount(g.words[i + 1]);
            lo = std::min(n, lo);
            hi = std::max(n, hi);
            sum += n;
        }
        check(lo < hi, "cluster list was not narrowed");
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 1000; ++i)
            plan = plan_view_lighting(lights, view, true, 16, history);
        const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start);
        std::printf("%s %d candidates %.2f us/view, %zu bytes, lights/cell %d %.2f %d\n",
                    perspective ? "perspective" : "ortho",
                    count,
                    elapsed.count(),
                    sizeof(g),
                    lo,
                    sum / 1152.,
                    hi);
    }
} // namespace

int main() {
    contacts();
    rooms();
    budgets();
    doorway();
    atlas();
    clusters(true, 21);
    clusters(false, 40);
    clusters(true, 80);
}

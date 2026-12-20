#include "scene_light_collector.hpp"

#include <core/tc_scene_render_state.h>
#include <termin/lighting/light_component.hpp>
#include <termin/tc_scene.hpp>
#include <termin_scene/internal/tc_scene_extension_registry.h>

#include <algorithm>
#include <cstdio>

namespace {

    using termin::Light;
    using termin::LightComponent;
    using termin::LightType;
    using termin::rendering_manager_detail::collect_lights;

    bool check_lights(tc_scene_handle scene, bool expect_baked) {
        const auto lights = collect_lights(scene);
        const auto directional = std::find_if(
            lights.begin(), lights.end(), [](const Light& light) { return light.type == LightType::Directional; });
        const auto point = std::find_if(
            lights.begin(), lights.end(), [](const Light& light) { return light.type == LightType::Point; });
        const auto spot = std::find_if(
            lights.begin(), lights.end(), [](const Light& light) { return light.type == LightType::Spot; });
        // This is the single list consumed by real-time lighting and shadow passes.
        if (lights.size() != (expect_baked ? 3u : 2u) || (directional != lights.end()) != expect_baked ||
            point == lights.end() || spot == lights.end() || !spot->shadows.enabled ||
            !point->stable_id || !spot->stable_id || point->stable_id == spot->stable_id ||
            (expect_baked && !directional->shadows.enabled)) {
            std::fprintf(stderr, "Unexpected dynamic, mixed or baked light/shadow membership\n");
            return false;
        }
        if (point->range || point->attenuation.constant != 1.0 || spot->position.x != 5 || spot->range != 10 ||
            spot->inner_angle != 0.1 || spot->outer_angle != 0.45 || spot->attenuation.constant != 0.25 ||
            spot->attenuation.linear != 0.5 || spot->attenuation.quadratic != 1.0) {
            std::fprintf(stderr, "Light capability lost the authored range, cone, transform or attenuation\n");
            return false;
        }
        return true;
    }

    bool run() {
        auto scene = termin::TcSceneRef::create("scene-light-collector");
        auto sun = scene.create_entity("Sun");
        auto bulb = scene.create_entity("Bulb");
        auto lamp = scene.create_entity("Lamp");
        auto* baked = new LightComponent();
        auto* dynamic = new LightComponent();
        auto* mixed = new LightComponent();
        sun.add_component(baked);
        bulb.add_component(dynamic);
        lamp.add_component(mixed);
        lamp.transform().set_local_position({5, 0, 0});
        dynamic->light_type = LightType::Point;
        mixed->light_type = LightType::Spot;
        mixed->shadows.enabled = baked->shadows.enabled = true;
        if (!mixed->set_bake_mode_str("mixed") || !baked->set_bake_mode_str("baked") ||
            !mixed->set_attenuation({0.25, 0.5, 1.0}) || !mixed->set_inner_angle(0.1) ||
            !mixed->set_outer_angle(0.45) || !mixed->set_range(10.0))
            return false;

        const auto handle = scene.handle();
        const uint8_t sky = 255;
        const float indirect[3] = {0.25f, 0.5f, 0.75f};
        const float sh[12] = {0.25f, 0.5f, 0.75f};
        tc_sky_visibility field{&sky, 1, 1, 1, {0, 0, 0}, 1, 0, nullptr, nullptr};
        if (!check_lights(handle, true) || !tc_scene_set_sky_visibility(handle, &field) || !check_lights(handle, true))
            return false;
        field.indirect = indirect;
        if (!tc_scene_set_sky_visibility(handle, &field) || !check_lights(handle, true))
            return false;
        field.indirect = nullptr;
        field.sh = sh;
        if (!tc_scene_set_sky_visibility(handle, &field) || !check_lights(handle, false))
            return false;
        // Removing a stale bake restores the same authored light and shadows.
        return tc_scene_set_sky_visibility(handle, nullptr) && check_lights(handle, true);
    }

} // namespace

int main() {
    tc_scene_ext_registry_init();
    tc_scene_render_state_extension_init();
    tc_scene_pool_init();
    const bool ok = run();
    tc_scene_pool_shutdown();
    tc_scene_ext_registry_shutdown();
    return ok ? 0 : 1;
}

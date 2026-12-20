#include "scene_light_collector.hpp"

extern "C" {
#include "core/tc_light_capability.h"
#include "core/tc_entity_pool.h"
#include "core/tc_scene.h"
#include "core/tc_scene_render_state.h"
}

namespace termin::rendering_manager_detail {

    struct LightCollection {
        std::vector<Light> lights;
        bool has_baked_lighting = false;
    };

    static bool collect_lights_cap_cb(tc_component* c, void* user_data) {
        auto& collection = *static_cast<LightCollection*>(user_data);
        const tc_light_capability* cap = tc_light_capability_get(c);
        if (!cap || !cap->vtable || !cap->vtable->get_light_data)
            return true;

        tc_light_data ld{};
        ld.attenuation[0] = 1.0;
        if (!cap->vtable->get_light_data(c, &ld))
            return true;

        // The same list drives shading and shadow maps. Visibility-only and
        // older indirect-RGB grids have no baked direct light to replace it.
        if (collection.has_baked_lighting && ld.bake_mode == TC_LIGHT_BAKE_BAKED)
            return true;

        Light light;
        // A prefab component may have the same source ID in multiple instances.
        uint64_t id = 14695981039346656037ull;
        auto append = [&](const char* text) {
            for (; text && *text; ++text)
                id = (id ^ static_cast<unsigned char>(*text)) * 1099511628211ull;
            id *= 1099511628211ull;
        };
        append(tc_entity_uuid(c->owner));
        if (c->source_id && *c->source_id)
            append(c->source_id);
        else
            id ^= tc_entity_component_index(c->owner, c);
        light.stable_id = id;
        light.type = static_cast<LightType>(ld.type);
        light.color = Vec3(ld.color[0], ld.color[1], ld.color[2]);
        light.intensity = ld.intensity;
        light.direction = Vec3(ld.direction[0], ld.direction[1], ld.direction[2]);
        light.position = Vec3(ld.position[0], ld.position[1], ld.position[2]);
        if (ld.has_range)
            light.range = ld.range;
        light.inner_angle = ld.inner_angle;
        light.outer_angle = ld.outer_angle;
        light.attenuation = {ld.attenuation[0], ld.attenuation[1], ld.attenuation[2]};
        light.shadows.enabled = ld.shadows.enabled;
        light.shadows.bias = ld.shadows.bias;
        light.shadows.normal_bias = ld.shadows.normal_bias;
        light.shadows.map_resolution = ld.shadows.map_resolution;
        light.shadows.cascade_count = ld.shadows.cascade_count;
        light.shadows.max_distance = ld.shadows.max_distance;
        light.shadows.split_lambda = ld.shadows.split_lambda;
        light.shadows.cascade_blend = ld.shadows.cascade_blend;
        light.shadows.blend_distance = ld.shadows.blend_distance;
        collection.lights.push_back(std::move(light));
        return true;
    }

    std::vector<Light> collect_lights(tc_scene_handle scene) {
        if (!tc_scene_handle_valid(scene))
            return {};

        tc_component_cap_id light_cap = tc_light_capability_id();
        if (light_cap == TC_COMPONENT_CAPABILITY_INVALID_ID)
            return {};

        const auto* field = tc_scene_get_sky_visibility(scene);
        LightCollection collection;
        collection.has_baked_lighting = field && field->sh;
        tc_scene_foreach_with_capability(scene,
                                         light_cap,
                                         collect_lights_cap_cb,
                                         &collection,
                                         TC_SCENE_FILTER_ENABLED | TC_SCENE_FILTER_ENTITY_ENABLED);

        return std::move(collection.lights);
    }

} // namespace termin::rendering_manager_detail

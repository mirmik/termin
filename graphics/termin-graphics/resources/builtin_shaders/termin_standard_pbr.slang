import termin_lighting;
import termin_shadows;
import termin_ibl;

public static const float TERMIN_STANDARD_PBR_PI = 3.14159265359;

public struct StandardPbrLighting {
    public float3 base_color;
    public float3 normal;
    public float3 view_direction;
    public float3 reflectance_zero;
    public float metallic;
    public float roughness;
    public float occlusion;
    public float normal_dot_view;
};

public StandardPbrLighting prepare_standard_pbr_lighting(
    float3 base_color,
    float3 normal_world,
    float metallic,
    float perceptual_roughness,
    float occlusion,
    float3 world_pos)
{
    StandardPbrLighting surface;
    surface.base_color = base_color;
    surface.normal = normalize(normal_world);
    surface.view_direction = normalize(get_camera_position() - world_pos);
    surface.metallic = saturate(metallic);
    surface.roughness = max(saturate(perceptual_roughness), 0.04);
    surface.occlusion = saturate(occlusion);
    surface.reflectance_zero = lerp(float3(0.04, 0.04, 0.04), base_color, surface.metallic);
    surface.normal_dot_view = max(dot(surface.normal, surface.view_direction), 0.001);
    return surface;
}

float distribution_ggx(float normal_dot_half, float roughness) {
    float alpha = roughness * roughness;
    float alpha_squared = alpha * alpha;
    float denominator = normal_dot_half * normal_dot_half * (alpha_squared - 1.0) + 1.0;
    return alpha_squared / (TERMIN_STANDARD_PBR_PI * denominator * denominator);
}

float geometry_smith(float normal_dot_view, float normal_dot_light, float roughness) {
    float remapped_roughness = roughness + 1.0;
    float k = (remapped_roughness * remapped_roughness) / 8.0;
    float view_term = normal_dot_view / (normal_dot_view * (1.0 - k) + k);
    float light_term = normal_dot_light / (normal_dot_light * (1.0 - k) + k);
    return view_term * light_term;
}

float3 fresnel_schlick(float cosine, float3 reflectance_zero) {
    return reflectance_zero + (1.0 - reflectance_zero) * pow(clamp(1.0 - cosine, 0.0, 1.0), 5.0);
}

public float3 standard_pbr_fresnel_roughness(StandardPbrLighting surface) {
    return surface.reflectance_zero +
        (max(float3(1.0 - surface.roughness), surface.reflectance_zero) - surface.reflectance_zero) *
        pow(clamp(1.0 - surface.normal_dot_view, 0.0, 1.0), 5.0);
}

public float3 standard_pbr_scene_ambient(StandardPbrLighting surface) {
    return get_ambient_color() * get_ambient_intensity() * surface.base_color * surface.occlusion;
}

public float3 standard_pbr_baked_diffuse(StandardPbrLighting surface, float3 indirect) {
    return indirect * surface.base_color * (1.0 - surface.metallic) * surface.occlusion;
}

// A lightmap supplies total diffuse lighting, but the specular response
// still depends on the view. Keep this function independent of the grid.
public float3 standard_pbr_environment_specular(StandardPbrLighting surface) {
    if (!has_environment_lighting() || surface.occlusion <= 0.0) return float3(0.0);
    float3 direction = reflect(-surface.view_direction, surface.normal);
    float3 radiance = sample_ibl_sky_radiance(direction, surface.roughness);
    float2 brdf = sample_ibl_brdf(surface.normal_dot_view, surface.roughness);
    return radiance * (surface.reflectance_zero * brdf.x + brdf.y) * surface.occlusion;
}

public float3 standard_pbr_indirect_lighting(StandardPbrLighting surface, float4 baked) {
    if (surface.occlusion <= 0.0) return float3(0.0);
    float3 bounced = standard_pbr_baked_diffuse(surface, baked.gba);
    if (!has_environment_lighting()) {
        return bounced + standard_pbr_scene_ambient(surface) * baked.r;
    }
    float3 weight = (1.0 - standard_pbr_fresnel_roughness(surface)) * (1.0 - surface.metallic);
    float3 diffuse = sample_ibl_diffuse_irradiance(surface.normal) * surface.base_color / TERMIN_STANDARD_PBR_PI;
    return bounced + weight * diffuse * baked.r * surface.occlusion + standard_pbr_environment_specular(surface);
}

public float3 standard_pbr_direct_lighting(StandardPbrLighting surface, float3 world_pos,
                                           int cloud_sun, float cloud_visibility) {
    float3 direct = float3(0.0, 0.0, 0.0);

#if TERMIN_SHADER_TARGET_VULKAN
    uint2 mask = cluster_lights(world_pos);
    while ((mask.x | mask.y) != 0u) {
        int light_index;
        if (mask.x != 0u) {
            light_index = int(firstbitlow(mask.x));
            mask.x &= mask.x - 1u;
        } else {
            light_index = 32 + int(firstbitlow(mask.y));
            mask.y &= mask.y - 1u;
        }
        if (light_index >= get_light_count()) break;
#else
    for (int light_index = 0; light_index < get_light_count(); ++light_index) {
#endif
        int light_type = get_light_type(light_index);
        float3 light_direction;
        float attenuation = 1.0;
        if (light_type == LIGHT_TYPE_DIRECTIONAL) {
            light_direction = normalize(-get_light_direction(light_index));
        } else {
            float3 to_light = get_light_position(light_index) - world_pos;
            float distance_to_light = length(to_light);
            light_direction = to_light / max(distance_to_light, 0.0001);
            attenuation = compute_distance_attenuation(
                get_light_attenuation(light_index), get_light_range(light_index), distance_to_light);
            if (light_type == LIGHT_TYPE_SPOT) {
                attenuation *= compute_spot_weight(
                    get_light_direction(light_index), light_direction,
                    get_light_inner_angle(light_index), get_light_outer_angle(light_index));
            }
        }

        float3 half_direction = normalize(surface.view_direction + light_direction);
        float normal_dot_light = max(dot(surface.normal, light_direction), 0.0);
        float normal_dot_half = max(dot(surface.normal, half_direction), 0.0);
        float half_dot_view = max(dot(half_direction, surface.view_direction), 0.0);

        float distribution = distribution_ggx(normal_dot_half, surface.roughness);
        float geometry = geometry_smith(surface.normal_dot_view, normal_dot_light, surface.roughness);
        float3 fresnel = fresnel_schlick(half_dot_view, surface.reflectance_zero);
        float3 specular = distribution * geometry * fresnel /
            (4.0 * surface.normal_dot_view * normal_dot_light + 0.0001);
        float3 diffuse_weight = (1.0 - fresnel) * (1.0 - surface.metallic);
        float3 diffuse = diffuse_weight * surface.base_color / TERMIN_STANDARD_PBR_PI;

        float shadow = 1.0;
        if (attenuation > 0.0 && normal_dot_light > 0.0) {
            shadow = compute_shadow_auto(light_index, world_pos);
        }

        if (light_index == cloud_sun) shadow *= cloud_visibility;
        float3 radiance = get_light_color(light_index) * get_light_intensity(light_index) * attenuation;
        direct += (diffuse + specular) * radiance * normal_dot_light * shadow;
    }

    return direct;
}

public float3 standard_pbr_direct_lighting(StandardPbrLighting surface, float3 world_pos) {
    return standard_pbr_direct_lighting(surface, world_pos, -1, 1.0);
}

import termin_prelude;

public static const int LIGHT_TYPE_DIRECTIONAL = 0;
public static const int LIGHT_TYPE_POINT = 1;
public static const int LIGHT_TYPE_SPOT = 2;
public static const int MAX_LIGHTS = 64;
public static const int MAX_PROBE_VOLUMES = 8;

public struct ProbeVolume {
    public float4 origin_spacing;
    public float4 size_columns;
    public float4 lower_row;
    public float4 upper_blend;
};

public struct LightData {
    float4 color_intensity;
    float4 direction_range;
    float4 position_type;
    float4 attenuation_inner;
    float4 outer_cascade;
};

public struct LightingBlock {
    LightData u_lights[MAX_LIGHTS];
    float4 u_ambient_data;
    float4 u_camera_light_count;
    float4 u_shadow_settings;
    float4 u_sky_origin_spacing;
    float4 u_sky_size_columns;
    float4 u_indirect_scale;
    float4 u_cluster_clip[4];
    float4 u_cluster_depth;
    uint4 u_cluster_masks[576];
    float4 u_contact_segments[64];
    uint4 u_contact_masks[16];
    float4 u_probe_atlas;
    ProbeVolume u_probe_volumes[MAX_PROBE_VOLUMES];
};

[[TerminScope("pass")]]
public ConstantBuffer<LightingBlock> lighting;

public int get_light_count() { return int(lighting.u_camera_light_count.w); }

// Each pair contains the sole endpoints, base radius and vertical reach.
// The mask is conservative and periodic. Only the exact receiver position
// determines occlusion, so neither the camera nor screen edges move it.
public float contact_visibility(float3 position, float3 normal) {
    if (lighting.u_contact_segments[0].w <= 0.0 || normal.z <= 0.35) return 1.0;
    int2 cell = int2(floor(position.xy)) & 7;
    uint mask = lighting.u_contact_masks[cell.y * 2 + (cell.x >> 2)][cell.x & 3];
    float occlusion = 0.0;
#if TERMIN_SHADER_TARGET_VULKAN
    while (mask != 0u) {
        int i = int(firstbitlow(mask));
        mask &= mask - 1u;
#else
    for (int i = 0; mask != 0u && i < 32; ++i, mask >>= 1u) {
        if ((mask & 1u) == 0u) continue;
#endif
        float4 a = lighting.u_contact_segments[2 * i];
        float4 b = lighting.u_contact_segments[2 * i + 1];
        float2 axis = b.xy - a.xy;
        float t = saturate(dot(position.xy - a.xy, axis) / max(dot(axis, axis), 1e-8));
        float3 delta = lerp(a.xyz, b.xyz, t) - position;
        float lift = saturate(delta.z / b.w);
        float radius = a.w * (1.0 + 0.5 * lift);
        float weight = saturate(1.0 - dot(delta.xy, delta.xy) / (radius * radius));
        float vertical = smoothstep(-0.035, -0.005, delta.z) * (1.0 - smoothstep(0.0, 1.0, lift));
        // Union by maximum. Overlapping contacts never multiply shadows.
        occlusion = max(occlusion, weight * weight * vertical);
    }
    return 1.0 - 0.62 * smoothstep(0.35, 0.85, normal.z) * occlusion;
}

// World space is common to opaque, blended and reconstructed MSAA samples.
// The CPU and shader both use Vulkan-native clip space before viewport flips.
public uint2 cluster_lights(float3 world_pos) {
    float4 params = lighting.u_cluster_depth;
    if (params.w == 0.0) return uint2(0xffffffffu, 0xffffffffu);
    float4 p = float4(world_pos, 1.0);
    float w = max(dot(lighting.u_cluster_clip[3], p), 1e-8);
    float2 xy = float2(dot(lighting.u_cluster_clip[0], p), dot(lighting.u_cluster_clip[1], p)) / w;
    float depth = params.z > 0.5 ? log2(w) : dot(lighting.u_cluster_clip[2], p) / w;
    int x = clamp(int((xy.x + 1.0) * 6.0), 0, 11);
    int y = clamp(int((xy.y + 1.0) * 4.0), 0, 7);
    int z = clamp(int(depth * params.x + params.y), 0, 11);
    int cell = (z * 8 + y) * 12 + x;
    uint4 pair = lighting.u_cluster_masks[cell >> 1];
    return (cell & 1) == 0 ? pair.xy : pair.zw;
}
public int get_light_type(int i) { return int(lighting.u_lights[i].position_type.w); }
public float3 get_light_color(int i) { return lighting.u_lights[i].color_intensity.rgb; }
public float get_light_intensity(int i) { return lighting.u_lights[i].color_intensity.w; }
public float3 get_light_direction(int i) { return lighting.u_lights[i].direction_range.xyz; }
public float3 get_light_position(int i) { return lighting.u_lights[i].position_type.xyz; }
public float get_light_range(int i) { return lighting.u_lights[i].direction_range.w; }
public float3 get_light_attenuation(int i) { return lighting.u_lights[i].attenuation_inner.xyz; }
public float get_light_inner_angle(int i) { return lighting.u_lights[i].attenuation_inner.w; }
public float get_light_outer_angle(int i) { return lighting.u_lights[i].outer_cascade.x; }
public float3 get_ambient_color() { return lighting.u_ambient_data.rgb; }
public float get_ambient_intensity() { return lighting.u_ambient_data.w; }
public float3 get_camera_position() { return lighting.u_camera_light_count.xyz; }
public int get_shadow_method() { return int(lighting.u_shadow_settings.x); }
public float get_shadow_softness() { return lighting.u_shadow_settings.y; }
public float get_shadow_bias() { return lighting.u_shadow_settings.z; }
public bool has_environment_lighting() { return lighting.u_shadow_settings.w > 0.5; }
public float4 get_sky_origin_spacing() { return lighting.u_sky_origin_spacing; }
public float4 get_sky_size_columns() { return lighting.u_sky_size_columns; }
public float3 get_indirect_scale() { return lighting.u_indirect_scale.rgb; }
public bool has_directional_baked_lighting() { return lighting.u_indirect_scale.w > 0.5; }
public float get_probe_bsp_height() { return lighting.u_indirect_scale.w - 1.0; }
public float2 get_probe_atlas_size() { return lighting.u_probe_atlas.xy; }
public int get_probe_volume_count() { return int(lighting.u_probe_atlas.z); }
public ProbeVolume get_probe_volume(int index) { return lighting.u_probe_volumes[index]; }
public int get_light_cascade_count(int i) { return int(lighting.u_lights[i].outer_cascade.y); }
public bool get_light_cascade_blend(int i) { return lighting.u_lights[i].outer_cascade.z > 0.5; }
public float get_light_blend_distance(int i) { return lighting.u_lights[i].outer_cascade.w; }

public float compute_distance_attenuation(float3 attenuation, float range, float dist) {
    float denom = attenuation.x + attenuation.y * dist + attenuation.z * dist * dist;
    if (denom <= 0.0) {
        return 0.0;
    }
    float weight = 1.0 / denom;
    if (range <= 0.0)
        return weight;
    // Same finite-range window as Light::distance_weight in the offline baker.
    float t = saturate((1.0 - dist / range) * 5.0);
    return weight * t * t * (3.0 - 2.0 * t);
}

public float compute_spot_weight(float3 light_dir, float3 L, float inner_angle, float outer_angle) {
    float cos_theta = dot(light_dir, -L);
    float cos_outer = cos(outer_angle);
    float cos_inner = cos(inner_angle);

    if (cos_theta <= cos_outer) return 0.0;
    if (cos_theta >= cos_inner) return 1.0;

    float t = (cos_theta - cos_outer) / (cos_inner - cos_outer);
    return t * t * (3.0 - 2.0 * t);
}

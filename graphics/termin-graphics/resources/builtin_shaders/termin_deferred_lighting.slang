import termin_prelude;
import termin_lighting;
import termin_standard_pbr;
import termin_sky_visibility;
#ifdef TERMIN_CLOUD_SHADOW
import termin_cloud_shadow;
#endif

struct DeferredParams {
    column_major float4x4 inverse_view_projection;
};

[[TerminScope("transient")]]
ConstantBuffer<DeferredParams> u_deferred_params;

public float4 shade_deferred_surface(float2 uv, float depth, float4 base_ao, float4 normal_rough, float4 metal_emit) {
    // The fullscreen quad UV encodes canonical Termin clip XY, and stored
    // scene depth is in [0, 1] even where the backend remaps clip-space Z.
    float4 clip = float4(uv * 2.0 - 1.0, depth, 1.0);
    float4 world_h = mul(u_deferred_params.inverse_view_projection, clip);
    float3 world_pos = world_h.xyz / world_h.w;

    // G-buffer roughness is signed for receivers whose diffuse is already
    // in metal_emit. Decode before the PBR clamp, preserving material AO.
    bool lightmapped = normal_rough.w < 0.0;
    StandardPbrLighting surface = prepare_standard_pbr_lighting(
        base_ao.rgb, normal_rough.xyz, metal_emit.x, abs(normal_rough.w), base_ao.a, world_pos);

#ifdef TERMIN_CLOUD_SHADOW
    float3 color = standard_pbr_direct_lighting(surface, world_pos, cloud_projection.sun, cloud_transmittance(world_pos));
#else
    float3 color = standard_pbr_direct_lighting(surface, world_pos);
#endif
    if (lightmapped) {
        color += standard_pbr_environment_specular(surface);
    } else if (surface.occlusion > 0.0) {
        // Project a few depth ULPs onto the receiver normal. This only
        // disambiguates the BSP side, never shifts direct light or shadows.
        float4 dz = mul(u_deferred_params.inverse_view_projection, float4(0.0, 0.0, 1.0, 0.0));
        float3 dpos = (dz.xyz - world_pos * dz.w) / world_h.w;
        float error = abs(dot(dpos, surface.normal)) * 0.00000048;
        float4 baked = sample_baked_lighting(world_pos, surface.normal, error);
        color += standard_pbr_indirect_lighting(surface, baked);
    }
    return float4(color * contact_visibility(world_pos, surface.normal) + metal_emit.yzw, 1.0);
}

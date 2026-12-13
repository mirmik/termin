import termin_prelude;

public struct LightmapParams {
    float4 unpack_scale;
};

[[TerminScope("pass")]]
public ConstantBuffer<LightmapParams> lightmap_params;

[[TerminScope("pass")]]
public Sampler2D lightmap;

// The atlas contains total diffuse irradiance divided by pi, including the
// sky. R is diagnostic sky visibility, not another factor in the shading.
public float3 lightmap_diffuse(float2 uv, float3 albedo, float metallic, float occlusion) {
    float3 irradiance_over_pi = lightmap.SampleLevel(uv, 0.0).gba * lightmap_params.unpack_scale.rgb;
    return irradiance_over_pi * albedo * (1.0 - saturate(metallic)) * saturate(occlusion);
}

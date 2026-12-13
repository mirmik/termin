import termin_prelude;
import termin_standard_pbr;
import termin_sky_visibility;

struct DeferredParams {
    column_major float4x4 inverse_view_projection;
};

[[TerminScope("transient")]]
ConstantBuffer<DeferredParams> u_deferred_params;

[[TerminScope("transient")]]
Sampler2D u_base_ao;
[[TerminScope("transient")]]
Sampler2D u_normal_rough;
[[TerminScope("transient")]]
Sampler2D u_metal_emit;
#if TERMIN_SHADER_TARGET_WEBGPU
[[TerminScope("transient")]]
DepthTexture2D u_scene_depth;
#else
[[TerminScope("transient")]]
Sampler2D u_scene_depth;
#endif
[[TerminScope("transient")]]
Sampler2D u_background;

struct FragmentInput {
    float2 uv : TEXCOORD0;
#if TERMIN_SHADER_TARGET_WEBGPU
    float4 position : SV_Position;
#endif
};

[shader("fragment")]
float4 fs_main(FragmentInput input) : SV_Target0 {
#if TERMIN_SHADER_TARGET_WEBGPU
    float depth = u_scene_depth.Load(int3(int2(input.position.xy), 0));
#else
    float depth = u_scene_depth.SampleLevel(input.uv, 0.0).r;
#endif
    if (depth >= 1.0) {
        return u_background.SampleLevel(input.uv, 0.0);
    }

    // The fullscreen quad UV encodes canonical Termin clip XY, and stored
    // scene depth is in [0, 1] even where the backend remaps clip-space Z.
    float4 clip = float4(input.uv * 2.0 - 1.0, depth, 1.0);
    float4 world_h = mul(u_deferred_params.inverse_view_projection, clip);
    float3 world_pos = world_h.xyz / world_h.w;

    float4 base_ao = u_base_ao.SampleLevel(input.uv, 0.0);
    float4 normal_rough = u_normal_rough.SampleLevel(input.uv, 0.0);
    float4 metal_emit = u_metal_emit.SampleLevel(input.uv, 0.0);
    StandardPbrLighting surface = prepare_standard_pbr_lighting(
        base_ao.rgb, normal_rough.xyz, metal_emit.x, normal_rough.w, base_ao.a, world_pos);

    float3 color = standard_pbr_direct_lighting(surface, world_pos);
    if (surface.occlusion > 0.0) {
        float4 baked = sample_baked_lighting(world_pos, surface.normal);
        color += standard_pbr_scene_ambient(surface) * baked.r + standard_pbr_baked_diffuse(surface, baked.gba);
    }
    return float4(color + metal_emit.yzw, 1.0);
}

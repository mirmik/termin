import termin_prelude;
import termin_deferred_lighting;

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

    float4 base_ao = u_base_ao.SampleLevel(input.uv, 0.0);
    float4 normal_rough = u_normal_rough.SampleLevel(input.uv, 0.0);
    float4 metal_emit = u_metal_emit.SampleLevel(input.uv, 0.0);
    return shade_deferred_surface(input.uv, depth, base_ao, normal_rough, metal_emit);
}

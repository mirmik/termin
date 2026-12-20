import termin_prelude;
#include "termin_deferred_lighting.slang"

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

float4 standard_deferred_lighting(FragmentInput input) {
#if TERMIN_SHADER_TARGET_WEBGPU
    float depth = u_scene_depth.Load(int3(int2(input.position.xy), 0));
#else
    float depth = u_scene_depth.SampleLevel(input.uv, 0.0).r;
#endif
    float4 result;
    if (depth >= 1.0) {
        result = u_background.SampleLevel(input.uv, 0.0);
    } else {
        float4 base_ao = u_base_ao.SampleLevel(input.uv, 0.0);
        float4 normal_rough = u_normal_rough.SampleLevel(input.uv, 0.0);
        float4 metal_emit = u_metal_emit.SampleLevel(input.uv, 0.0);
        result = shade_deferred_surface(input.uv, depth, base_ao, normal_rough, metal_emit);
    }
    return result;
}

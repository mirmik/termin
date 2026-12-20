import termin_prelude;
#include "termin_deferred_lighting.slang"

[[TerminScope("transient")]] Sampler2DMS<float4, 4> u_base_ao;
[[TerminScope("transient")]] Sampler2DMS<float4, 4> u_normal_rough;
[[TerminScope("transient")]] Sampler2DMS<float4, 4> u_metal_emit;
[[TerminScope("transient")]] Sampler2DMS<float, 4> u_scene_depth;
[[TerminScope("transient")]] Sampler2D u_background;

struct FragmentInput {
    float2 uv : TEXCOORD0;
    uint sample_index : SV_SampleIndex;
};

float4 standard_deferred_lighting_msaa4(float2 uv, int index) {
    uint width, height;
    u_background.GetDimensions(width, height);
    int2 pixel = int2(uv * float2(width, height));
    float depth = u_scene_depth.Load(pixel, index);
    float4 result;
    if (depth >= 1.0) {
        result = u_background.SampleLevel(uv, 0.0);
    } else {
        result = shade_deferred_surface(uv, depth, u_base_ao.Load(pixel, index),
                                        u_normal_rough.Load(pixel, index), u_metal_emit.Load(pixel, index));
    }
    return result;
}

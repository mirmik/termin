import termin_prelude;
import termin_deferred_lighting;

[[TerminScope("transient")]] Sampler2DMS<float4, 4> u_base_ao;
[[TerminScope("transient")]] Sampler2DMS<float4, 4> u_normal_rough;
[[TerminScope("transient")]] Sampler2DMS<float4, 4> u_metal_emit;
[[TerminScope("transient")]] Sampler2DMS<float, 4> u_scene_depth;
[[TerminScope("transient")]] Sampler2D u_background;

struct FragmentInput {
    float2 uv : TEXCOORD0;
    uint sample_index : SV_SampleIndex;
};

[shader("fragment")]
float4 fs_main(FragmentInput input) : SV_Target0 {
    // Reconstruct from the same subpixel location as the stored depth.
    // Load uses Termin's top-left origin, independent of native fragment coordinates.
    float2 uv = EvaluateAttributeAtSample(input.uv, int(input.sample_index));
    uint width, height;
    u_background.GetDimensions(width, height);
    int2 pixel = int2(uv * float2(width, height));
    int index = int(input.sample_index);
    float depth = u_scene_depth.Load(pixel, index);
    if (depth >= 1.0) {
        return u_background.SampleLevel(uv, 0.0);
    }
    return shade_deferred_surface(uv, depth, u_base_ao.Load(pixel, index),
                                  u_normal_rough.Load(pixel, index), u_metal_emit.Load(pixel, index));
}

#include "termin_homogeneous_fog_camera.slang"

[[TerminScope("transient")]] Sampler2DMS<float4, 4> scene_hdr;
[[TerminScope("transient")]] Sampler2DMS<float, 4> scene_depth;

struct FragmentInput {
    float2 uv : TEXCOORD0;
    uint sample_index : SV_SampleIndex;
};

[shader("fragment")]
float4 fs_main(FragmentInput input) : SV_Target0 {
    int index = int(input.sample_index);
    float2 uv = EvaluateAttributeAtSample(input.uv, index);
    uint width, height, samples;
    scene_hdr.GetDimensions(width, height, samples);
    int2 pixel = int2(uv * float2(width, height));
    return fog_at_scene_depth(scene_hdr.Load(pixel, index), uv, scene_depth.Load(pixel, index));
}

#include "termin_sunlit_scene_depth.slang"

[[TerminScope("transient")]] Sampler2D scene_hdr;
[[TerminScope("transient")]] Sampler2D scene_depth;

[shader("fragment")]
float4 fs_main(float2 uv : TEXCOORD0) : SV_Target0 {
    uint width, height;
    scene_hdr.GetDimensions(width, height);
    int3 texel = int3(int2(uv * float2(width, height)), 0);
    return sunlit_at_scene_depth(scene_hdr.Load(texel), uv, scene_depth.Load(texel).r);
}

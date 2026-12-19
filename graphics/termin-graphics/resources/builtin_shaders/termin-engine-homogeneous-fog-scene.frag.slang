#include "termin_homogeneous_fog_camera.slang"

[[TerminScope("transient")]] TerminTexel2D scene_hdr;
#if TERMIN_SHADER_TARGET_WEBGPU
[[TerminScope("transient")]] DepthTexture2D scene_depth;
#else
[[TerminScope("transient")]] Sampler2D scene_depth;
#endif

[shader("fragment")]
float4 fs_main(float2 uv : TEXCOORD0) : SV_Target0 {
    uint width, height;
    scene_hdr.GetDimensions(width, height);
    int3 texel = int3(int2(uv * float2(width, height)), 0);
    return fog_at_scene_depth(scene_hdr.Load(texel), uv, scene_depth.Load(texel).r);
}

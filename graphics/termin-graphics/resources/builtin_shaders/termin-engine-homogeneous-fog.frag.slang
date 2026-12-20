#include "termin_homogeneous_fog_camera.slang"

[[TerminScope("transient")]] TerminTexel2D scene_hdr;
[[TerminScope("transient")]] TerminTexel2D linear_depth;

[shader("fragment")]
float4 fs_main(float2 uv : TEXCOORD0) : SV_Target0 {
    uint width, height;
    scene_hdr.GetDimensions(width, height);
    int3 texel = int3(int2(uv * float2(width, height)), 0);
    float4 scene = scene_hdr.Load(texel);
    if (fog.extinction == 0.0 || fog.max_distance == 0.0) return scene;

    TerminViewRay ray = make_termin_view_ray(uv, fog.inverse_projection, fog.inverse_view);
    float distance_m = termin_ray_distance_linear_inverse(
        ray, linear_depth.Load(texel).r, fog.near_far, fog.max_distance);
    return apply_homogeneous_fog(scene, distance_m, fog.extinction, fog.scattering_color);
}

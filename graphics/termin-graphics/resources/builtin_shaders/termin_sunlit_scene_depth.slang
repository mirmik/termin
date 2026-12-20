#define TERMIN_CLOUD_SHADOW 1
import termin_atmosphere_view;
#include "termin_sunlit_transfer.slang"

[[TerminScope("transient")]] ConstantBuffer<Sunlight> sunlight;

float4 sunlit_at_scene_depth(float4 scene, float2 uv, float depth) {
    if (fog.max_distance == 0.0) return scene;
    TerminViewRay ray = make_termin_view_ray(uv, fog.inverse_projection, fog.inverse_view);
    float d = termin_ray_distance_clip(ray, uv, depth, fog.inverse_projection, fog.max_distance);
    int samples;
    float4 transfer = atmosphere_ray_transfer(ray, d, fog.field, fog.step_size, sunlight, samples);
    return float4(transfer.rgb + transfer.a * scene.rgb, scene.a);
}

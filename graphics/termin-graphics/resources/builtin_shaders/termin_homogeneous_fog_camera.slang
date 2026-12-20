import termin_prelude;
import termin_view_ray;
import termin_homogeneous_fog;

struct FogParams {
    column_major float4x4 inverse_projection;
    column_major float4x4 inverse_view;
    float2 near_far;
    float max_distance;
    float extinction;
    float3 scattering_color;
};

[[TerminScope("pass")]] ConstantBuffer<FogParams> fog;

float4 fog_at_scene_depth(float4 scene, float2 uv, float depth) {
    if (fog.extinction == 0.0 || fog.max_distance == 0.0) return scene;
    TerminViewRay ray = make_termin_view_ray(uv, fog.inverse_projection, fog.inverse_view);
    float distance_m = termin_ray_distance_clip(ray, uv, depth, fog.inverse_projection, fog.max_distance);
    return apply_homogeneous_fog(scene, distance_m, fog.extinction, fog.scattering_color);
}

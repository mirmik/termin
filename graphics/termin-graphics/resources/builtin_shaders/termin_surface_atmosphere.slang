#define TERMIN_CLOUD_SHADOW 1
#include "termin_sunlit_transfer.slang"

struct SurfaceAtmosphere {
    float3 orthographic_axis;
    float max_distance;
    float step_size;
    float _padding0, _padding1, _padding2;
    Sunlight sun;
    TerminAtmosphere field;
};

[[TerminScope("transient")]] ConstantBuffer<SurfaceAtmosphere> surface_atmosphere;

// The alpha blend that follows mixes two colours already transported
// to the same eye. It must leave the material's opacity unchanged.
public float4 sunlit_transparent_surface(float4 color, float3 world_pos) {
    if (surface_atmosphere.max_distance == 0.0) return color;
    float3 offset = world_pos - get_camera_position();
    float3 axis = surface_atmosphere.orthographic_axis;
    bool ortho = any(axis != 0.0);
    float d = ortho ? dot(axis, offset) : length(offset);
    if (d <= 0.0) return color;
    TerminViewRay ray;
    ray.origin = ortho ? world_pos - d * axis : get_camera_position();
    ray.direction = ortho ? axis : offset / d;
    ray.meters_per_view_y = 1.0; // world distance is known
    int samples;
    float4 transfer = atmosphere_ray_transfer(ray, min(d, surface_atmosphere.max_distance),
                                               surface_atmosphere.field, surface_atmosphere.step_size,
                                               surface_atmosphere.sun, samples);
    return float4(transfer.rgb + transfer.a * color.rgb, color.a);
}

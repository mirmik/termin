// Termin screen UVs start at the top left. The camera looks along +Y.
// The medium starts at view Y = 0, independent of the near clipping plane.
// This is the eye for perspective and a different point per orthographic pixel.
public struct TerminViewRay {
    public float3 origin;
    public float3 direction;
    public float meters_per_view_y;
};

public TerminViewRay make_termin_view_ray(float2 uv, float4x4 inverse_projection, float4x4 inverse_view) {
    float4 near_h = mul(inverse_projection, float4(uv * 2.0 - 1.0, 0.0, 1.0));
    float4 dz = mul(inverse_projection, float4(0.0, 0.0, 1.0, 0.0));
    float3 near_point = near_h.xyz / near_h.w;
    // The projected line is near_h + clip_z * dz. Differentiate after
    // homogeneous division to avoid dividing by a tiny W at the far plane.
    float3 tangent = dz.xyz - near_point * dz.w;
    float3 step_y = tangent / tangent.y;
    float3 view_origin = near_point - near_point.y * step_y;
    float3 world_step = mul(inverse_view, float4(step_y, 0.0)).xyz;

    TerminViewRay ray;
    ray.origin = mul(inverse_view, float4(view_origin, 1.0)).xyz;
    ray.meters_per_view_y = length(world_step);
    ray.direction = world_step / ray.meters_per_view_y;
    return ray;
}

// DepthPass stores 1 - (view_y - near) / (far - near). Zero denotes
// background, where the medium can extend beyond the camera's far plane.
public float termin_ray_distance_linear_inverse(TerminViewRay ray, float depth, float2 near_far, float max_distance) {
    if (depth <= 0.0) return max_distance;
    float view_y = near_far.x + (1.0 - depth) * (near_far.y - near_far.x);
    return clamp(view_y * ray.meters_per_view_y, 0.0, max_distance);
}

// Standard G-buffer stores TerminClip Z in [0, 1], cleared to one.
public float termin_ray_distance_clip(TerminViewRay ray, float2 uv, float depth,
                                     float4x4 inverse_projection, float max_distance) {
    if (depth >= 1.0) return max_distance;
    float4 view_h = mul(inverse_projection, float4(uv * 2.0 - 1.0, depth, 1.0));
    return clamp((view_h.y / view_h.w) * ray.meters_per_view_y, 0.0, max_distance);
}

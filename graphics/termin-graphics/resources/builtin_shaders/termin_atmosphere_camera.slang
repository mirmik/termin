import termin_prelude;
__exported import termin_view_ray;
__exported import termin_atmosphere;

public struct AtmosphereParams {
    public column_major float4x4 inverse_projection;
    public column_major float4x4 inverse_view;
    public float2 near_far;
    public float max_distance;
    public float step_size;
    public TerminAtmosphere field;
};

[[TerminScope("pass")]] public ConstantBuffer<AtmosphereParams> fog;
[[TerminScope("transient")]] public Sampler2D scene_hdr;
[[TerminScope("transient")]] public Sampler2D linear_depth;

public int3 atmosphere_texel(float2 uv) {
    uint width, height;
    scene_hdr.GetDimensions(width, height);
    return int3(int2(uv * float2(width, height)), 0);
}

public float2 atmosphere_view_interval(float2 uv, int3 texel, bool glowing, out TerminViewRay ray) {
    ray = make_termin_view_ray(uv, fog.inverse_projection, fog.inverse_view);
    float distance_m = termin_ray_distance_linear_inverse(
        ray, linear_depth.Load(texel).r, fog.near_far, fog.max_distance);
    return termin_atmosphere_interval(fog.field, ray.origin, ray.direction, distance_m, glowing);
}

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

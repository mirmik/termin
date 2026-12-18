import termin_prelude;
import termin_homogeneous_fog;
import termin_lighting;

struct SurfaceFog {
    float3 scattering_color;
    float extinction;
    float3 orthographic_axis;
    float max_distance;
};

// Lightmapped and cloud-shadow materials can already use all four pass UBO slots.
[[TerminScope("transient")]] ConstantBuffer<SurfaceFog> surface_fog;

public float4 fog_transparent_surface(float4 color, float3 world_pos) {
    if (surface_fog.max_distance == 0.0 || surface_fog.extinction == 0.0) return color;
    float3 offset = world_pos - get_camera_position();
    float3 axis = surface_fog.orthographic_axis;
    float distance_m = any(axis != 0.0) ? dot(axis, offset) : length(offset);
    return apply_homogeneous_fog(color, clamp(distance_m, 0.0, surface_fog.max_distance),
                                 surface_fog.extinction, surface_fog.scattering_color);
}

import termin_prelude;
import termin_atmosphere;
import termin_cloud_projection;

struct CloudMapParams {
    TerminAtmosphere field;
    CloudProjection projection;
};

[[TerminScope("pass")]] ConstantBuffer<CloudMapParams> cloud_map;

[shader("fragment")]
float fs_main(float2 uv : TEXCOORD0) : SV_Target0 {
    CloudProjection proj = cloud_map.projection;
    float2 tile = floor(uv * CLOUD_TILES);
    float slice = tile.y * CLOUD_TILES + tile.x;
    if (slice >= CLOUD_LAST_SLICE) return 0.0;
    float z = lerp(proj.start_z, proj.end_z, slice / CLOUD_LAST_SLICE);
    float2 xy = proj.origin + (uv * CLOUD_TILES - tile) * proj.size_m;
    float3 p = float3(xy + proj.slope * (z - proj.start_z), z);
    float3 delta = float3(proj.slope, 1.0) * (proj.end_z - z);
    float distance_m = length(delta);
    float3 to_sun = delta / distance_m;
    float tau = termin_sun_optical_depth(cloud_map.field, p, to_sun, distance_m, proj.steps);
    return min(tau, 65504.0);
}

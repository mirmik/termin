import termin_prelude;
import termin_cloud_projection;

[[TerminScope("pass")]] public ConstantBuffer<CloudProjection> cloud_projection;
[[TerminScope("pass")]] Sampler2D cloud_shadow;

float cloud_tau(float2 uv, float slice) {
    float row = floor(slice / CLOUD_TILES);
    float2 tile = float2(slice - row * CLOUD_TILES, row);
    return cloud_shadow.SampleLevel((tile + uv) / CLOUD_TILES, 0.0).r;
}

public float cloud_transmittance(float3 p) {
    if (cloud_projection.sun < 0) return 1.0;
    float dz = p.z - cloud_projection.start_z;
    float z = dz / (cloud_projection.end_z - cloud_projection.start_z);
    if (z >= 1.0) return 1.0;
    float2 xy = p.xy - cloud_projection.slope * dz;
    float2 uv = (xy - cloud_projection.origin) / cloud_projection.size_m;
    if (any(uv < 0.0) || any(uv >= 1.0)) return 1.0;
    // These local volumes have been excluded from the atlas. Skip even
    // the intersection tests outside their projected footprint.
    float tau = 0.0;
    if (cloud_projection.direct_count > 0u && all(xy >= cloud_projection.bounds.xy) &&
        all(xy <= cloud_projection.bounds.zw)) {
        float3 direction = normalize(float3(cloud_projection.slope, 1.0))
                         * sign(cloud_projection.end_z - cloud_projection.start_z);
        float distance_m = (cloud_projection.end_z - p.z) / direction.z;
        for (uint j = 0; j < cloud_projection.direct_count; ++j) {
            tau += cloud_projection.density[j]
                 * termin_region_path(cloud_projection.local[j], p, direction, distance_m);
        }
    }
    if (cloud_projection.steps == 0) return exp(-tau);
    // Keep the entire bilinear footprint inside one tile.
    float half_texel = 0.5 / cloud_projection.resolution;
    uv = clamp(uv, half_texel, 1.0 - half_texel);
    if (z <= 0.0) return exp(-tau - cloud_tau(uv, 0.0));

    float slice = z * CLOUD_LAST_SLICE;
    float lo = floor(slice);
    float hi = min(lo + 1.0, CLOUD_LAST_SLICE);
    return exp(-tau - lerp(cloud_tau(uv, lo), cloud_tau(uv, hi), slice - lo));
}

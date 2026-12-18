import termin_prelude;

// Shared world-space density, independent of the camera and step length.
public struct TerminCloudLayer {
    public float bottom, top, feather, density;
    public float inverse_scale, coverage;
    public float2 shift;
};

public struct TerminAtmosphereRegion {
    public float3 center;
    public float feather;
    public float3 radii;
    public uint layers;
};

public struct TerminAtmosphere {
    public float3 scattering_color;
    public float local_density;
    public TerminCloudLayer lower;
    public TerminCloudLayer upper;
    public TerminAtmosphereRegion local_fog;
    public TerminAtmosphereRegion gap;
};

[[TerminScope("pass")]] public Sampler2D coverage_tile;

float edge_profile(float distance_from_edge, float feather) {
    if (distance_from_edge <= 0.0) return 0.0;
    if (feather == 0.0) return 1.0;
    return smoothstep(0.0, feather, distance_from_edge);
}

public float termin_region_weight(TerminAtmosphereRegion region, float3 p) {
    float3 q = (p - region.center) / region.radii;
    return edge_profile(1.0 - length(q), region.feather);
}

bool active_layer(TerminCloudLayer layer) {
    return layer.density > 0.0 && layer.coverage > 0.0;
}

float layer_density(TerminCloudLayer layer, float3 p, bool upper) {
    if (!active_layer(layer) || p.z <= layer.bottom || p.z >= layer.top) return 0.0;
    float height = (p.z - layer.bottom) / (layer.top - layer.bottom);
    float profile = edge_profile(2.0 * min(height, 1.0 - height), layer.feather);
    if (layer.coverage >= 1.0) return profile * layer.density;

    // The primary XY pattern moves rigidly with the wind. A finer, slanted
    // slice of the other channel varies the silhouette through the layer.
    float2 uv = p.xy * layer.inverse_scale - layer.shift;
    float2 base = coverage_tile.SampleLevel(uv, 0.0).rg;
    float2 detail_uv = uv * 3.0 + p.z * layer.inverse_scale * float2(1.7, -2.3);
    float2 detail = coverage_tile.SampleLevel(detail_uv, 0.0).gr;
    float2 noise = lerp(base, detail, 0.28);
    float mask = smoothstep(0.0, 0.32, (upper ? noise.g : noise.r) + 1.32 * layer.coverage - 1.0);
    return profile * layer.density * mask;
}

public float termin_atmosphere_density(TerminAtmosphere field, float3 p) {
    float low = layer_density(field.lower, p, false);
    float high = layer_density(field.upper, p, true);
    if (field.gap.layers != 0u && low + high > 0.0) {
        float retained = 1.0 - termin_region_weight(field.gap, p);
        if ((field.gap.layers & 1u) != 0u) low *= retained;
        if ((field.gap.layers & 2u) != 0u) high *= retained;
    }
    float local = 0.0;
    if (field.local_density > 0.0) local = field.local_density * termin_region_weight(field.local_fog, p);
    return low + high + local;
}

// Accumulate the smallest enclosing segment of the volumes actually hit.
// A reversed interval is empty. For a single volume both ends are exact.
void extend_interval(inout float2 bounds, float near_t, float far_t, float distance_m) {
    near_t = max(0.0, near_t);
    far_t = min(far_t, distance_m);
    if (near_t < far_t) {
        bounds.x = min(bounds.x, near_t);
        bounds.y = max(bounds.y, far_t);
    }
}

void include_layer(inout float2 bounds, TerminCloudLayer layer, float z, float dz, float distance_m) {
    if (!active_layer(layer)) return;
    if (dz == 0.0) {
        if (z > layer.bottom && z < layer.top) bounds = float2(0.0, distance_m);
        return;
    }
    float a = (layer.bottom - z) / dz;
    float b = (layer.top - z) / dz;
    extend_interval(bounds, min(a, b), max(a, b), distance_m);
}

public struct TerminAtmosphereIntervals {
    public float2 lower, upper, local;
    public float2 bounds() {
        return float2(min(min(lower.x, upper.x), local.x), max(max(lower.y, upper.y), local.y));
    }
};

public TerminAtmosphereIntervals termin_atmosphere_intervals(TerminAtmosphere field, float3 origin, float3 direction,
                                                              float distance_m, bool include_emission) {
    TerminAtmosphereIntervals result;
    result.lower = result.upper = result.local = float2(distance_m, 0.0);
    include_layer(result.lower, field.lower, origin.z, direction.z, distance_m);
    include_layer(result.upper, field.upper, origin.z, direction.z, distance_m);
    if (field.local_density > 0.0 || include_emission) {
        // Transform the ellipsoid to a unit sphere. Keep t in world metres.
        // Measuring the closest point avoids subtracting two large squared
        // distances when a thin volume is far from the eye.
        float3 o = (origin - field.local_fog.center) / field.local_fog.radii;
        float3 d = direction / field.local_fog.radii;
        float d2 = dot(d, d);
        float t = -dot(o, d) / d2;
        float3 closest = o + d * t;
        float chord2 = 1.0 - dot(closest, closest);
        if (chord2 > 0.0) {
            float half_length = sqrt(chord2 / d2);
            extend_interval(result.local, t - half_length, t + half_length, distance_m);
        }
    }
    return result;
}

public float2 termin_atmosphere_interval(TerminAtmosphere field, float3 origin, float3 direction,
                                         float distance_m, bool include_emission) {
    return termin_atmosphere_intervals(field, origin, direction, distance_m, include_emission).bounds();
}

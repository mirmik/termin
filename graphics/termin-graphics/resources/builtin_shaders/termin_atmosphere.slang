import termin_prelude;
__exported import termin_atmosphere_region;

// Shared world-space density, independent of the camera and step length.
public struct TerminCloudLayer {
    public float bottom, top, feather, density;
    public float inverse_scale, coverage;
    public float2 shift;
};

public struct TerminAtmosphereVolume {
    public TerminAtmosphereRegion region;
    public float3 scattering;
    public float density;
    public float3 emission;
    public float min_step;
};

public struct TerminAtmosphere {
    public float3 scattering_color;
    public uint volume_count;
    public TerminCloudLayer lower;
    public TerminCloudLayer upper;
    public TerminAtmosphereRegion gap;
    public TerminAtmosphereVolume volumes[TERMIN_MAX_VOLUMES];
};

[[TerminScope("pass")]] public Sampler2D coverage_tile;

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

float layers_density(TerminAtmosphere field, float3 p) {
    float low = layer_density(field.lower, p, false);
    float high = layer_density(field.upper, p, true);
    if (field.gap.flags != 0u && low + high > 0.0) {
        float retained = 1.0 - region_weight(field.gap, p, false);
        if ((field.gap.flags & 1u) != 0u) low *= retained;
        if ((field.gap.flags & 2u) != 0u) high *= retained;
    }
    return low + high;
}

public struct TerminMediumSample {
    public float density;
    public float3 scattering; // Sum of density * colour, in inverse metres.
    public float3 emission;
};

public TerminMediumSample termin_medium_sample(TerminAtmosphere field, float3 p, uint volume_mask) {
    TerminMediumSample m;
    m.density = layers_density(field, p);
    m.scattering = field.scattering_color * m.density;
    m.emission = 0.0;
    if (volume_mask != 0u) {
        for (uint j = 0; j < field.volume_count; ++j) {
            if ((volume_mask & (1u << j)) == 0u) continue;
            TerminAtmosphereVolume v = field.volumes[j];
            float weight = region_weight(v.region, p, v.region.flags == 1u);
            float sigma = v.density * weight;
            m.density += sigma;
            m.scattering += v.scattering * sigma;
            m.emission += v.emission * weight;
        }
    }
    return m;
}

// The same integral handles absorbing and purely emissive segments.
public void termin_integrate_medium(inout float4 transfer, TerminMediumSample m, float3 light, float ds) {
    float tau = m.density * ds;
    float step_T = exp(-tau);
    float weight = tau < 0.001 ? 1.0 - tau * (0.5 - tau / 6.0) : (1.0 - step_T) / tau;
    transfer.rgb += transfer.a * (ds * weight) * (m.scattering * light + m.emission);
    transfer.a *= step_T;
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
    public float2 volumes[TERMIN_MAX_VOLUMES];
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
    [unroll]
    for (int j = 0; j < TERMIN_MAX_VOLUMES; ++j) {
        float2 hit = float2(distance_m, 0.0);
        if (uint(j) < field.volume_count) {
            TerminAtmosphereVolume v = field.volumes[j];
            if (v.density > 0.0 || (include_emission && any(v.emission > 0.0))) {
                hit = region_interval(v.region, origin, direction, distance_m);
                extend_interval(result.local, hit.x, hit.y, distance_m);
            }
        }
        result.volumes[j] = hit;
    }
    return result;
}

public float2 termin_atmosphere_interval(TerminAtmosphere field, float3 origin, float3 direction,
                                         float distance_m, bool include_emission) {
    return termin_atmosphere_intervals(field, origin, direction, distance_m, include_emission).bounds();
}

// Extinction toward the light is additive. Integrate each local chord on
// its own domain so a thin volume cannot fall between distant cloud samples.
public float termin_sun_optical_depth(TerminAtmosphere field, float3 origin, float3 direction,
                                      float distance_m, int steps) {
    float2 layers = float2(distance_m, 0.0);
    include_layer(layers, field.lower, origin.z, direction.z, distance_m);
    include_layer(layers, field.upper, origin.z, direction.z, distance_m);
    float tau = 0.0;
    if (layers.y > layers.x) {
        float ds = (layers.y - layers.x) / float(steps);
#if TERMIN_SHADER_TARGET_VULKAN
        [loop]
#endif
        for (int i = 0; i < steps; ++i) {
            float3 p = origin + direction * (layers.x + (float(i) + 0.5) * ds);
            tau += layers_density(field, p) * ds;
        }
    }
    for (uint j = 0; j < field.volume_count; ++j) {
        TerminAtmosphereVolume v = field.volumes[j];
        if (v.density <= 0.0) continue;
        tau += v.density * termin_region_path(v.region, origin, direction, distance_m);
    }
    return tau;
}

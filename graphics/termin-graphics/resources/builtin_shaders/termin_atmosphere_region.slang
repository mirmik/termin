public struct TerminAtmosphereRegion {
    public float3 center;
    public float feather;
    public float3 radii;
    public uint flags; // Layer mask for the gap, 0 ellipsoid / 1 box for a volume.
};

public static const int TERMIN_MAX_VOLUMES = 4;

public float edge_profile(float distance_from_edge, float feather) {
    if (distance_from_edge <= 0.0) return 0.0;
    if (feather == 0.0) return 1.0;
    return smoothstep(0.0, feather, distance_from_edge);
}

public float region_weight(TerminAtmosphereRegion region, float3 p, bool box) {
    float3 q = abs((p - region.center) / region.radii);
    float radius = box ? max(q.x, max(q.y, q.z)) : length(q);
    return edge_profile(1.0 - radius, region.feather);
}

// Accumulate the smallest enclosing segment of the volumes actually hit.
// A reversed interval is empty. For a single volume both ends are exact.
public void extend_interval(inout float2 bounds, float near_t, float far_t, float distance_m) {
    near_t = max(0.0, near_t);
    far_t = min(far_t, distance_m);
    if (near_t < far_t) {
        bounds.x = min(bounds.x, near_t);
        bounds.y = max(bounds.y, far_t);
    }
}

float2 box_interval(float3 o, float3 d, float distance_m) {
    float2 empty = float2(distance_m, 0.0);
    float2 clip = float2(0.0, distance_m);
    // Expand these short fixed loops in Slang. Passing [unroll] to FXC
    // also forces it to expand the enclosing, variable-length ray march.
    [ForceUnroll]
    for (int axis = 0; axis < 3; ++axis) {
        if (d[axis] == 0.0) {
            if (abs(o[axis]) >= 1.0) return empty;
        } else {
            float2 hit = (float2(-1.0, 1.0) - o[axis]) / d[axis];
            clip.x = max(clip.x, min(hit.x, hit.y));
            clip.y = min(clip.y, max(hit.x, hit.y));
        }
    }
    return clip.x < clip.y ? clip : empty;
}

public float2 region_interval(TerminAtmosphereRegion region, float3 origin, float3 direction, float distance_m) {
    float3 o = (origin - region.center) / region.radii;
    float3 d = direction / region.radii;
    float2 result = float2(distance_m, 0.0);
    if (region.flags == 1u) {
        result = box_interval(o, d, distance_m);
    } else {
        // Closest point on the transformed ray avoids catastrophic cancellation
        // when viewing a thin ellipsoid from a long distance.
        float d2 = dot(d, d);
        float t = -dot(o, d) / d2;
        float3 closest = o + d * t;
        float chord2 = 1.0 - dot(closest, closest);
        if (chord2 > 0.0) {
            float half_length = sqrt(chord2 / d2);
            extend_interval(result, t - half_length, t + half_length, distance_m);
        }
    }
    return result;
}

// Optical path length weighted by the local density profile. The atlas,
// direct solar rays and receivers below atlas resolution use this routine.
public float termin_region_path(TerminAtmosphereRegion region, float3 origin, float3 direction, float distance_m) {
    float2 hit = region_interval(region, origin, direction, distance_m);
    if (hit.y <= hit.x) return 0.0;
    if (region.feather == 0.0) return hit.y - hit.x;
    float ds = (hit.y - hit.x) / 8.0;
    float sum = 0.0;
    [ForceUnroll]
    for (int i = 0; i < 8; ++i) {
        float3 p = origin + direction * (hit.x + (float(i) + 0.5) * ds);
        sum += region_weight(region, p, region.flags == 1u);
    }
    return sum * ds;
}

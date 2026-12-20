import termin_prelude;
import termin_atmosphere;
import termin_view_ray;
import termin_lighting;
import termin_shadows;

struct Sunlight {
    float local_step_size;
    int show_sample_count;
    int padding;
    int sun;
    float light_distance;
    int light_steps;
    int stage; // 0 full, 1 half transfer, 2 reconstruction, 3 reconstruction with edge rays
    int skip_empty;
};

#ifdef TERMIN_CLOUD_SHADOW
import termin_cloud_shadow;

float transmittance_to_sun(TerminAtmosphere field, Sunlight sunlight, float3 p, float3 to_sun) {
    return cloud_transmittance(p);
}
#else
// Start at the current scattering event, not at the camera or the layer
// boundary. Only extinction between this point and the light casts a shadow.
float transmittance_to_sun(TerminAtmosphere field, Sunlight sunlight, float3 p, float3 to_sun) {
    float tau = termin_sun_optical_depth(field, p, to_sun, sunlight.light_distance, sunlight.light_steps);
    return exp(-tau);
}
#endif

void sort_events(inout float2 a, inout float2 b) {
    if (b.x < a.x) {
        float2 tmp = a;
        a = b;
        b = tmp;
    }
}

// Compress only steps wholly in empty space. A skipped gap never restarts
// the midpoint lattice, even for overlapping layers or an emissive ellipsoid.
int2 empty_steps(float end, float begin, float start, int count, float step_size) {
    int first = clamp(int(ceil((end - start) / step_size)), 0, count);
    int last = clamp(int(floor((begin - start) / step_size)), first, count);
    return int2(first, last - first);
}

// All intersections are clipped to the camera and opaque depth. Advance
// strictly to the next entry/exit. Simultaneous events share one boundary.
bool active_until(float2 hit, float start, inout float end) {
    if (hit.x >= hit.y || hit.y <= start) return false;
    bool inside = hit.x <= start;
    end = min(end, inside ? hit.y : hit.x);
    return inside;
}

float4 atmosphere_ray_transfer(TerminViewRay ray, float distance_m, TerminAtmosphere field,
                                float step_size, Sunlight sunlight, out int samples) {
    samples = 0;
    float4 transfer = float4(0.0, 0.0, 0.0, 1.0);
    if (distance_m <= 0.0) return transfer;
    TerminAtmosphereIntervals events = termin_atmosphere_intervals(field, ray.origin, ray.direction, distance_m, true);
    float2 interval = events.bounds();
    float span = interval.y - interval.x;
    if (span <= 0.0) return transfer;

    float3 fill = get_ambient_color() * get_ambient_intensity();
    int sun = sunlight.sun;
    float3 to_sun = 0.0;
    float3 direct = 0.0;
    if (sun >= 0) {
        to_sun = normalize(-get_light_direction(sun));
        // Isotropic phase function, normalized over the sphere.
        direct = get_light_color(sun) * (get_light_intensity(sun) * 0.07957747154594767);
    }

    bool split = sunlight.local_step_size > 0.0;
    int count = min(int(ceil(span / step_size)), 4096);
    int2 gap0 = int2(0, 0), gap1 = int2(0, 0);
    if (!split && sunlight.skip_empty != 0) {
        float2 a = events.lower, b = events.upper, c = events.local;
        sort_events(a, b);
        sort_events(b, c);
        sort_events(a, b);
        gap0 = empty_steps(a.y, b.x, interval.x, count, step_size);
        gap1 = empty_steps(max(a.y, b.y), c.x, interval.x, count, step_size);
        // Missing intervals sort last. No gap can extend past the last
        // actual medium, including a partially occupied final step.
        if (b.y <= b.x) gap0.y = 0;
        if (c.y <= c.x) gap1.y = 0;
        count -= gap0.y + gap1.y;
    }
#if TERMIN_SHADER_TARGET_VULKAN
    [loop]
#endif
    for (int run = 0; run < 2 * (2 + TERMIN_MAX_VOLUMES) - 1; ++run) {
        float begin = interval.x;
        float end = interval.y;
        float step_m = step_size;
        uint mask = 0xffffffffu;
        if (split) {
            bool low = active_until(events.lower, begin, end);
            bool high = active_until(events.upper, begin, end);
            mask = 0u;
            // Only expand the four volume tests, never the outer march in FXC.
            [ForceUnroll]
            for (int j = 0; j < TERMIN_MAX_VOLUMES; ++j) {
                if (active_until(events.volumes[j], begin, end)) {
                    mask |= 1u << j;
                    step_m = min(step_m, max(sunlight.local_step_size, field.volumes[j].min_step));
                }
            }
            // One grid for all active media. Only shorten the last step:
            // moving the far clip must not shift earlier scattering events.
            span = end - begin;
            count = low || high || mask != 0u ? int(ceil(span / step_m)) : 0;
        }
#if TERMIN_SHADER_TARGET_VULKAN
        [loop]
#endif
        for (int i = 0; i < count; ++i) {
            int sample_index = i + (i >= gap0.x ? gap0.y : 0);
            sample_index += sample_index >= gap1.x ? gap1.y : 0;
            float offset = float(sample_index) * step_m;
            float ds = min(step_m, max(span - offset, 0.0));
            float3 p = ray.origin + ray.direction * (begin + offset + ds * 0.5);
            ++samples;
            TerminMediumSample m = termin_medium_sample(field, p, mask);
            if (m.density <= 0.0 && !any(m.emission > 0.0)) continue;
            float3 light = fill;
            if (m.density > 0.0 && sun >= 0) {
                float visibility = compute_directional_shadow(sun, p);
                if (visibility > 0.0) light += direct * visibility * transmittance_to_sun(field, sunlight, p, to_sun);
            }
            termin_integrate_medium(transfer, m, light, ds);
            if (transfer.a <= 1e-6) return transfer;
        }
        if (end >= interval.y) break;
        interval.x = end;
    }
    return transfer;
}

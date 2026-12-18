import termin_prelude;
import termin_atmosphere_camera;
import termin_lighting;
import termin_shadows;

struct Sunlight {
    float3 emission;
    int sun;
    float light_distance;
    int light_steps;
    int stage; // 0 full, 1 half transfer, 2 reconstruction, 3 reconstruction with edge rays
    int skip_empty;
};

// Pass slots 4..7 are occupied by fog, lighting, shadow_block and
// cloud_projection in the mapped variant.
#ifdef TERMIN_CLOUD_SHADOW
[[TerminScope("transient")]]
#else
[[TerminScope("pass")]]
#endif
ConstantBuffer<Sunlight> sunlight;

#ifdef TERMIN_CLOUD_SHADOW
import termin_cloud_shadow;

float transmittance_to_sun(float3 p, float3 to_sun) {
    return cloud_transmittance(p);
}
#else
// Start at the current scattering event, not at the camera or the layer
// boundary. Only extinction between this point and the light casts a shadow.
float transmittance_to_sun(float3 p, float3 to_sun) {
    float2 interval = termin_atmosphere_interval(fog.field, p, to_sun, sunlight.light_distance, false);
    float span = interval.y - interval.x;
    if (span <= 0.0) return 1.0;
    float ds = span / float(sunlight.light_steps);
    float tau = 0.0;
#if TERMIN_SHADER_TARGET_VULKAN
    [loop]
#endif
    for (int i = 0; i < sunlight.light_steps; ++i) {
        float3 q = p + to_sun * (interval.x + (float(i) + 0.5) * ds);
        tau += termin_atmosphere_density(fog.field, q) * ds;
        if (tau >= 13.815511) return 0.0;
    }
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
int2 empty_steps(float end, float begin, float start, int count) {
    int first = clamp(int(ceil((end - start) / fog.step_size)), 0, count);
    int last = clamp(int(floor((begin - start) / fog.step_size)), first, count);
    return int2(first, last - first);
}

float4 atmosphere_transfer(float2 uv, int3 texel) {
    float4 identity = float4(0.0, 0.0, 0.0, 1.0);
    if (fog.max_distance == 0.0) return identity;
    bool glowing = any(sunlight.emission > 0.0);
    TerminViewRay ray = make_termin_view_ray(uv, fog.inverse_projection, fog.inverse_view);
    float distance_m = termin_ray_distance_linear_inverse(ray, linear_depth.Load(texel).r, fog.near_far, fog.max_distance);
    TerminAtmosphereIntervals events = termin_atmosphere_intervals(fog.field, ray.origin, ray.direction, distance_m, glowing);
    float2 interval = events.bounds();
    float span = interval.y - interval.x;
    if (span <= 0.0) return identity;

    float3 fill = get_ambient_color() * get_ambient_intensity();
    int sun = sunlight.sun;
    float3 to_sun = 0.0;
    float3 direct = 0.0;
    if (sun >= 0) {
        to_sun = normalize(-get_light_direction(sun));
        // Isotropic phase function, normalized over the sphere.
        direct = get_light_color(sun) * (get_light_intensity(sun) * 0.07957747154594767);
    }

    float3 radiance = 0.0;
    float transmission = 1.0;
    int count = min(int(ceil(span / fog.step_size)), 4096);
    int2 gap0 = int2(0, 0), gap1 = int2(0, 0);
    if (sunlight.skip_empty != 0) {
        float2 a = events.lower, b = events.upper, c = events.local;
        sort_events(a, b);
        sort_events(b, c);
        sort_events(a, b);
        gap0 = empty_steps(a.y, b.x, interval.x, count);
        gap1 = empty_steps(max(a.y, b.y), c.x, interval.x, count);
        // Missing intervals sort last. No gap can extend past the last
        // actual medium, including a partially occupied final step.
        if (b.y <= b.x) gap0.y = 0;
        if (c.y <= c.x) gap1.y = 0;
        count -= gap0.y + gap1.y;
    }
#if TERMIN_SHADER_TARGET_VULKAN
    [loop]
#endif
    for (int i = 0; i < count; ++i) {
        int sample_index = i + (i >= gap0.x ? gap0.y : 0);
        sample_index += sample_index >= gap1.x ? gap1.y : 0;
        float start = float(sample_index) * fog.step_size;
        float ds = min(fog.step_size, max(span - start, 0.0));
        float3 p = ray.origin + ray.direction * (interval.x + start + ds * 0.5);
        float density = termin_atmosphere_density(fog.field, p);
        float local = glowing ? termin_region_weight(fog.field.local_fog, p) : 0.0;
        if (density <= 0.0 && local <= 0.0) continue;

        float3 lighting_here = fill;
        if (density > 0.0 && sun >= 0) {
            float visibility = compute_directional_shadow(sun, p);
            if (visibility > 0.0) lighting_here += direct * visibility * transmittance_to_sun(p, to_sun);
        }

        // Integrate the segment with constant source and extinction. Local
        // emission is in radiance/metre and also works in transparent air.
        float tau = density * ds;
        float step_T = exp(-tau);
        float weight = tau < 0.001 ? 1.0 - tau * (0.5 - tau / 6.0) : (1.0 - step_T) / tau;
        float3 source = density * fog.field.scattering_color * lighting_here + sunlight.emission * local;
        radiance += transmission * (ds * weight) * source;
        transmission *= step_T;
        if (transmission <= 1e-6) break;
    }
    return float4(radiance, transmission);
}

float4 sunlit_atmosphere(float2 uv) {
    int3 texel = atmosphere_texel(uv);
#if TERMIN_SHADER_TARGET_VULKAN
    if (sunlight.stage == 1) {
        uint width, height;
        linear_depth.GetDimensions(width, height);
        int2 size = int2(width, height);
        // Anchor each 2x2 cell at the centre of its top-left full texel.
        texel.xy = int2(uv * float2((size + 1) / 2)) * 2;
        uv = (float2(texel.xy) + 0.5) / float2(size);
    }
#endif
    float4 transfer = atmosphere_transfer(uv, texel);
#if TERMIN_SHADER_TARGET_VULKAN
    if (sunlight.stage == 1) return transfer;
#endif
    float4 scene = scene_hdr.Load(texel);
    return float4(transfer.rgb + transfer.a * scene.rgb, scene.a);
}

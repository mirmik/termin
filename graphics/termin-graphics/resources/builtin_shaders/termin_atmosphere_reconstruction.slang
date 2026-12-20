#include "termin_sunlit_atmosphere.slang"

[[TerminScope("transient")]] Sampler2D half_transfer;

float view_depth(float inverse) {
    return fog.near_far.x + (1.0 - inverse) * (fog.near_far.y - fog.near_far.x);
}

float4 reconstruct_atmosphere(float2 uv) {
    int3 texel = atmosphere_texel(uv);
    float4 scene = scene_hdr.Load(texel);
    if (fog.max_distance == 0.0) return scene;

    uint width, height;
    half_transfer.GetDimensions(width, height);
    int2 last = int2(width, height) - 1;
    int2 base = texel.xy / 2;
    float2 t = float2(texel.xy - base * 2) * 0.5;
    float center = linear_depth.Load(texel).r;
    float depth = view_depth(center);
    float tolerance = max(0.1, 0.02 * depth);
    float4 sum = 0.0, nearest = 0.0;
    float total = 0.0, best = 1e30;

    [ForceUnroll]
    for (int i = 0; i < 4; ++i) {
        int2 offset = int2(i & 1, i / 2);
        float weight = (offset.x == 0 ? 1.0 - t.x : t.x) * (offset.y == 0 ? 1.0 - t.y : t.y);
        if (weight <= 0.0) continue;
        int2 q = min(base + offset, last);
        float d = linear_depth.Load(int3(q * 2, 0)).r;
        float4 transfer = half_transfer.Load(int3(q, 0));
        float delta = abs(view_depth(d) - depth);
        if (delta < best) {
            nearest = transfer;
            best = delta;
        }
        // Never mix the sky sentinel with a distant surface.
        if ((center <= 0.0) == (d <= 0.0) && delta <= tolerance) {
            sum += transfer * weight;
            total += weight;
        }
    }

    float4 transfer;
    if (sunlight.stage == 3 && total < 1.0) {
        transfer = atmosphere_transfer(uv, texel);
    } else {
        transfer = total > 0.0 ? sum / total : nearest;
    }
    return float4(transfer.rgb + transfer.a * scene.rgb, scene.a);
}

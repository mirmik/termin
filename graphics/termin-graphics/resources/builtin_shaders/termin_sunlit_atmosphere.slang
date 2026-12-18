import termin_atmosphere_camera;
#include "termin_sunlit_transfer.slang"

// Pass slots 4..7 are occupied by fog, lighting, shadow_block and
// cloud_projection in the mapped variant.
#ifdef TERMIN_CLOUD_SHADOW
[[TerminScope("transient")]]
#else
[[TerminScope("pass")]]
#endif
ConstantBuffer<Sunlight> sunlight;

float4 atmosphere_transfer(float2 uv, int3 texel) {
    TerminViewRay ray = make_termin_view_ray(uv, fog.inverse_projection, fog.inverse_view);
    float distance_m = termin_ray_distance_linear_inverse(ray, linear_depth.Load(texel).r, fog.near_far, fog.max_distance);
    int samples;
    float4 transfer = atmosphere_ray_transfer(ray, distance_m, fog.field, fog.step_size, sunlight, samples);
    if (sunlight.show_sample_count != 0) {
        // Lossless byte pair through RGBA16F and a linear UNORM display.
        return float4(float2(samples & 255, samples >> 8) / 255.0, transfer.a, 0.0);
    }
    return transfer;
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

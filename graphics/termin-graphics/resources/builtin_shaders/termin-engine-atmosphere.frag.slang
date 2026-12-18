import termin_atmosphere_camera;

[shader("fragment")]
float4 fs_main(float2 uv : TEXCOORD0) : SV_Target0 {
    int3 texel = atmosphere_texel(uv);
    float4 scene = scene_hdr.Load(texel);
    if (fog.max_distance == 0.0) return scene;

    TerminViewRay ray;
    float2 interval = atmosphere_view_interval(uv, texel, false, ray);
    float span = interval.y - interval.x;
    if (span <= 0.0) return scene;

    // With a constant source color, optical depths add. Compute exp once.
    // The host rejects configurations requiring more than 4096 steps.
    float tau = 0.0;
    int count = min(int(ceil(span / fog.step_size)), 4096);
#if TERMIN_SHADER_TARGET_VULKAN
    [loop]
#endif
    for (int i = 0; i < count; ++i) {
        float start = float(i) * fog.step_size;
        float ds = min(fog.step_size, max(span - start, 0.0));
        float3 p = ray.origin + ray.direction * (interval.x + start + ds * 0.5);
        tau += termin_atmosphere_density(fog.field, p) * ds;
        if (tau >= 13.815511) break; // less than 10^-6 transmission remains
    }
    float transmission = exp(-tau);
    float3 scattered_light = fog.field.scattering_color * (1.0 - transmission);
    return float4(scattered_light + transmission * scene.rgb, scene.a);
}

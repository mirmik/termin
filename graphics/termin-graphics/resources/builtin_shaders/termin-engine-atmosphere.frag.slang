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

    // A field with just the two cloud decks has constant scattering colour.
    // Integrate optical depth alone in that case, as in the original pass.
    // The host rejects configurations requiring more than 4096 steps.
    float4 transfer = float4(0.0, 0.0, 0.0, 1.0);
    float tau = 0.0;
    int count = min(int(ceil(span / fog.step_size)), 4096);
#if TERMIN_SHADER_TARGET_VULKAN
    [loop]
#endif
    for (int i = 0; i < count; ++i) {
        float start = float(i) * fog.step_size;
        float ds = min(fog.step_size, max(span - start, 0.0));
        float3 p = ray.origin + ray.direction * (interval.x + start + ds * 0.5);
        TerminMediumSample m = termin_medium_sample(fog.field, p, 0xffffffffu);
        if (fog.field.volume_count == 0u) {
            tau += m.density * ds;
            if (tau >= 13.815511) break;
        } else if (m.density > 0.0) {
            m.emission = 0.0;
            termin_integrate_medium(transfer, m, float3(1.0), ds);
            if (transfer.a <= 1e-6) break;
        }
    }
    if (fog.field.volume_count == 0u) {
        transfer.a = exp(-tau);
        transfer.rgb = fog.field.scattering_color * (1.0 - transfer.a);
    }
    return float4(transfer.rgb + transfer.a * scene.rgb, scene.a);
}

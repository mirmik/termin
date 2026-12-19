// Portable split-sum helpers for solid and vertical-gradient environments.
import termin_prelude;

[[TerminScope("pass")]]
public Sampler2D ibl_prefiltered_specular;

[[TerminScope("pass")]]
public Sampler2D ibl_brdf_lut;

// The sky is invariant under rotation around Z. Sample its elevation and
// perceptual roughness directly, with more resolution near the horizon.
// Matches the signed-square parameterization in EnvironmentLightingPass.
public float3 sample_ibl_sky_radiance(float3 direction, float roughness) {
    float z = direction.z * rsqrt(max(dot(direction, direction), 1.0e-20));
    float height = sign(z) * sqrt(saturate(abs(z)));
    float2 texel = float2(64.0 * height + 64.5, 16.0 * saturate(roughness) + 0.5);
    return ibl_prefiltered_specular.SampleLevel(texel / float2(129.0, 17.0), 0.0).rgb;
}

// Material shaders address the original range of logical levels 0..6.
public float3 sample_ibl_prefiltered_specular(float3 direction, float lod) {
    return sample_ibl_sky_radiance(direction, lod / 6.0);
}

public float2 sample_ibl_brdf(float normal_dot_view, float roughness) {
    return ibl_brdf_lut.SampleLevel(float2(normal_dot_view, roughness), 0.0).rg;
}

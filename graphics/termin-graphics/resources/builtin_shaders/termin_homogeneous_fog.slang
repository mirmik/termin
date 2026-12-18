// Linear radiance along one visible path. Preserve the material's coverage
// for the ordinary straight-alpha blend or the subsequent MSAA resolve.
public float4 apply_homogeneous_fog(float4 scene, float distance_m, float extinction, float3 scattering_color) {
    float transmission = exp(-extinction * distance_m);
    return float4(scattering_color * (1.0 - transmission) + scene.rgb * transmission, scene.a);
}

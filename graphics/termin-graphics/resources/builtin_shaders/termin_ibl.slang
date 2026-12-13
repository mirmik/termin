import termin_prelude;
__exported import termin_ibl_specular;

[[TerminScope("pass")]]
public Sampler2D ibl_diffuse_irradiance;

public float3 sample_ibl_diffuse_irradiance(float3 direction) {
    return ibl_diffuse_irradiance.Sample(termin_ibl_octahedral_uv(direction)).rgb;
}

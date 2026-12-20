import termin_prelude;
__exported import termin_ibl_specular;

public float3 sample_ibl_diffuse_irradiance(float3 direction) {
    // At roughness one the GGX prefilter is the cosine-weighted mean.
    return sample_ibl_sky_radiance(direction, 1.0) * 3.14159265358979323846;
}

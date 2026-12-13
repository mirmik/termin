import termin_prelude;
import termin_lighting;

[[TerminScope("pass")]]
public Sampler2D sky_visibility;

// Each XY slice occupies one tile. Bilinear samples stay within the centres
// of the boundary texels. Only the interpolation between Z slices is manual.
float4 sky_visibility_slice(float2 xy, float z, float2 size, float2 tiles) {
    float row = floor(z / tiles.x);
    float2 tile = float2(z - row * tiles.x, row);
    float2 uv = (tile * size + xy + 0.5) / (size * tiles);
    return sky_visibility.SampleLevel(uv, 0.0);
}

// R is sky visibility. GBA is linear diffuse indirect RGB, including 1/pi.
public float4 sample_baked_lighting(float3 world_pos) {
    float4 open_sky = float4(1.0, 0.0, 0.0, 0.0);
    float4 grid = get_sky_origin_spacing();
    if (grid.w <= 0.0) return open_sky;
    float3 size = get_sky_size_columns().xyz;
    float3 p = (world_pos - grid.xyz) / grid.w;
    if (any(p < 0.0) || any(p > size - 1.0)) return open_sky;
    float columns = get_sky_size_columns().w;
    float2 tiles = float2(columns, ceil(size.z / columns));
    float low = floor(p.z);
    float high = min(low + 1.0, size.z - 1.0);
    float4 baked = lerp(sky_visibility_slice(p.xy, low, size.xy, tiles),
                        sky_visibility_slice(p.xy, high, size.xy, tiles), p.z - low);
    // R8 samplers return an implicit alpha of one. A zero scale on all
    // three channels prevents this from adding blue light to sky-only grids.
    return float4(baked.r, baked.gba * get_indirect_scale());
}

public float sample_sky_visibility(float3 world_pos) {
    return sample_baked_lighting(world_pos).r;
}

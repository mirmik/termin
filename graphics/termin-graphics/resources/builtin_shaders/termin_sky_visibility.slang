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

float4 sample_baked_plane(float3 p, float3 size, float2 tiles, float plane) {
    float offset = plane * size.z;
    float low = floor(p.z);
    float high = min(low + 1.0, size.z - 1.0);
    return lerp(sky_visibility_slice(p.xy, offset + low, size.xy, tiles),
                sky_visibility_slice(p.xy, offset + high, size.xy, tiles), p.z - low);
}

// R is sky visibility. GBA is linear diffuse indirect RGB, including 1/pi.
// The receiver supplies its normalized, normal-mapped world-space normal.
public float4 sample_baked_lighting(float3 world_pos, float3 normal_world) {
    float4 open_sky = float4(1.0, 0.0, 0.0, 0.0);
    float4 grid = get_sky_origin_spacing();
    if (grid.w <= 0.0) return open_sky;
    float3 size = get_sky_size_columns().xyz;
    float3 p = (world_pos - grid.xyz) / grid.w;
    if (any(p < 0.0) || any(p > size - 1.0)) return open_sky;
    float columns = get_sky_size_columns().w;
    bool directional = has_directional_baked_lighting();
    // A wall or floor can lie exactly on a lattice plane. Bias the receiver
    // into the visible half-space so it does not read only probes inside
    // the solid. Keep the outside test at the actual fragment position.
    if (directional) p = clamp(p + 0.5 * normal_world, 0.0, size - 1.0);
    float layers = size.z * (directional ? 4.0 : 1.0);
    float2 tiles = float2(columns, ceil(layers / columns));
    float4 baked = sample_baked_plane(p, size, tiles, 0.0);
    float3 indirect = baked.gba;
    if (directional) {
        float3 x = sample_baked_plane(p, size, tiles, 1.0).gba;
        float3 y = sample_baked_plane(p, size, tiles, 2.0).gba;
        float3 z = sample_baked_plane(p, size, tiles, 3.0).gba;
        indirect = max(0.0, indirect + normal_world.x * x + normal_world.y * y + normal_world.z * z);
    }
    // R8 samplers return an implicit alpha of one. A zero scale on all
    // three channels prevents this from adding blue light to sky-only grids.
    return float4(baked.r, indirect * get_indirect_scale());
}

// Callers without a normal receive the direction-independent DC term.
public float4 sample_baked_lighting(float3 world_pos) {
    return sample_baked_lighting(world_pos, float3(0.0));
}

public float sample_sky_visibility(float3 world_pos) {
    return sample_baked_lighting(world_pos).r;
}

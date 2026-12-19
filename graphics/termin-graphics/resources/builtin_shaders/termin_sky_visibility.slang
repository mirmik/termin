import termin_prelude;
import termin_lighting;

[[TerminScope("pass")]]
public Sampler2D sky_visibility;

// Each XY slice occupies one tile. Bilinear samples stay within the centres
// of the boundary texels. Only the interpolation between Z slices is manual.
// Address is the number of tile columns and the first atlas row of this grid.
float4 sky_visibility_slice(float2 xy, float z, float2 size, float2 address) {
    float row = floor(z / address.x);
    float2 tile = float2(z - row * address.x, row);
    float2 uv = (tile * size + xy + float2(0.5, address.y + 0.5)) / get_probe_atlas_size();
    return sky_visibility.SampleLevel(uv, 0.0);
}

float4 sample_baked_plane(float3 p, float3 size, float2 tiles, float plane) {
    float offset = plane * size.z;
    float low = floor(p.z);
    float high = min(low + 1.0, size.z - 1.0);
    return lerp(sky_visibility_slice(p.xy, offset + low, size.xy, tiles),
                sky_visibility_slice(p.xy, offset + high, size.xy, tiles), p.z - low);
}

// Integer loads are essential for references and plane coefficients. Even
// a small bilinear contribution from a neighbouring record can change a bit.
float4 probe_atlas_load(int2 address) {
#if TERMIN_SHADER_TARGET_WEBGPU
    // Slang 2026.5.2 lowers combined Sampler2D.Load to textureLoad with
    // the sampler as coordinates. Project out the texture before loading.
    return sky_visibility.__getTexture().Load(int3(address, 0));
#else
    return sky_visibility.Load(int3(address, 0));
#endif
}

float4 probe_texel(int3 p, int plane, int3 size, int2 address) {
    int layer = p.z + plane * size.z;
    int2 tile = int2(layer % address.x, layer / address.x);
    return probe_atlas_load(tile * size.xy + p.xy + int2(0, address.y));
}

int probe_ref(float2 halves) {
    return int(halves.x) + 2048 * int(halves.y);
}

// Adjacent cells share these corner values. The bias vanishes on every
// face, edge or vertex touching a masked cell, even for grazing normals.
float probe_bias_weight(int mask, float3 local) {
    float4 xy = float4(1.0 - local.x, local.x, 1.0 - local.x, local.x)
              * float4(1.0 - local.y, 1.0 - local.y, local.y, local.y);
    int4 bits = int4(mask) >> int4(0, 1, 2, 3);
    float4 z = lerp(float4(bits & 1), float4((bits >> 4) & 1), local.z);
    return smoothstep(0.0, 1.0, 1.0 - dot(xy, z));
}

float4 probe_node_texel(int i, int width, int first_row) {
    return probe_atlas_load(int2(i % width, first_row + i / width));
}

float4 sample_visible_probes(int root, int3 cell, float3 local, float3 n, int3 size, int2 address) {
    int width = int(get_probe_atlas_size().x);
    int first_row = address.y + ((4 * size.z + address.x - 1) / address.x) * size.y;
    int mask = root;
    // GLSL 4.5 does not guarantee GL_EXT_control_flow_attributes. Slang
    // requests that extension for explicit loop hints on desktop GL.
#if TERMIN_SHADER_TARGET_VULKAN
    [loop]
#endif
    for (int depth = 0; depth < 16 && mask >= 256; ++depth) {
        int i = 3 * (mask - 256);
        float4 plane = probe_node_texel(i, width, first_row)
                     + probe_node_texel(i + 1, width, first_row) * (1.0 / 2048.0);
        float4 children = probe_node_texel(i + 2, width, first_row);
        mask = probe_ref(dot(plane, float4(local, 1.0)) >= 0.0 ? children.zw : children.xy);
    }
    float3 delta = mask == 255 ? local : clamp(local, 0.0001, 0.9999);
    float total = 0.0;
    float4 sum = float4(0.0);
#if TERMIN_SHADER_TARGET_VULKAN
    [loop]
#endif
    for (int i = 0; i < 8; ++i) {
        if ((mask & (1 << i)) == 0) continue;
        int3 offset = int3(i & 1, (i >> 1) & 1, i >> 2);
        float3 w = lerp(1.0 - delta, delta, float3(offset));
        float weight = w.x * w.y * w.z;
        int3 p = min(cell + offset, size - 1);
        float4 sample = probe_texel(p, 0, size, address);
        sample.gba += n.x * probe_texel(p, 1, size, address).gba
                    + n.y * probe_texel(p, 2, size, address).gba
                    + n.z * probe_texel(p, 3, size, address).gba;
        sum += weight * sample;
        total += weight;
    }
    if (total <= 0.0) return float4(0.0);
    return float4(sum.r, max(0.0, sum.gba) * get_indirect_scale()) / total;
}

// R is sky visibility. GBA is linear diffuse indirect RGB, including 1/pi.
// The receiver supplies its normalized, normal-mapped world-space normal.
float4 sample_baked_grid(float3 world_pos, float3 normal_world, float position_error,
                         float4 grid, float4 size_columns, float first_row) {
    float4 open_sky = float4(1.0, 0.0, 0.0, 0.0);
    if (grid.w <= 0.0) return open_sky;
    float3 size = size_columns.xyz;
    float3 p = (world_pos - grid.xyz) / grid.w;
    if (any(p < 0.0) || any(p > size - 1.0)) return open_sky;
    bool directional = has_directional_baked_lighting();
    float2 tiles = float2(size_columns.w, first_row);
    if (directional) {
        float3 biased = clamp(p + 0.5 * normal_world, 0.0, size - 1.0);
        if (get_probe_bsp_height() > 0.0) {
            int3 last = max(int3(size) - 2, 0);
            // A depth reconstruction can land just behind the surface.
            // Resolve the side in cell coordinates, bounding the correction
            // to keep well separated faces on opposite sides of thin walls.
            int3 base = int3(p);
            float tie = clamp(position_error / grid.w, 0.00001, 0.01);
            float3 local = p - float3(base) + tie * normal_world;
            int3 cell = clamp(base + int3(floor(local)), int3(0), last);
            local = clamp(local + float3(base - cell), 0.0, min(1.0, size - 1.0));
            int root = int(probe_texel(cell, 1, int3(size), int2(tiles)).r);
            if (root < 255) {
                if (root < 0)
                    root = -root - 1 + 2048 * int(probe_texel(cell, 2, int3(size), int2(tiles)).r);
                return sample_visible_probes(root, cell, local, normal_world, int3(size), int2(tiles));
            }
            if (root > 255) {
                float bias = lerp(0.00001, 0.5, probe_bias_weight(root - 255, local));
                biased = clamp(p + bias * normal_world, 0.0, size - 1.0);
            }
        }
        p = biased;
    }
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

public float4 sample_baked_lighting(float3 world_pos, float3 normal_world, float position_error) {
    // Highest resolution first. An interior fragment reads only one grid.
    // Blend lighting after each grid resolves its own visibility and SH.
    int count = get_probe_volume_count();
    float4 result = float4(0.0);
    float remaining = 1.0;
#if TERMIN_SHADER_TARGET_VULKAN
    [loop]
#endif
    for (int i = 0; i <= count; ++i) {
        float4 grid = get_sky_origin_spacing();
        float4 size_columns = get_sky_size_columns();
        float first_row = 0.0;
        float weight = 1.0;
        if (i < count) {
            ProbeVolume volume = get_probe_volume(i);
            float3 outside = max(volume.lower_row.xyz - world_pos, world_pos - volume.upper_blend.xyz);
            float distance = max(max(outside.x, outside.y), outside.z);
            if (distance >= volume.upper_blend.w) continue;
            weight = 1.0 - smoothstep(0.0, volume.upper_blend.w, distance);
            grid = volume.origin_spacing;
            size_columns = volume.size_columns;
            first_row = volume.lower_row.w;
        }
        result += remaining * weight * sample_baked_grid(world_pos, normal_world, position_error,
                                                          grid, size_columns, first_row);
        if (weight >= 1.0) break;
        remaining *= 1.0 - weight;
    }
    return result;
}

public float4 sample_baked_lighting(float3 world_pos, float3 normal_world) {
    return sample_baked_lighting(world_pos, normal_world, 0.0);
}

// Callers without a normal receive the direction-independent DC term.
public float4 sample_baked_lighting(float3 world_pos) {
    return sample_baked_lighting(world_pos, float3(0.0));
}

public float sample_sky_visibility(float3 world_pos) {
    return sample_baked_lighting(world_pos).r;
}

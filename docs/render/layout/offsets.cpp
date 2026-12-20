// Run from the repository root. See docs/render/layout.md for the two build commands.
#include "shadow_bindings.hpp"
#include <termin/lighting/lighting_ubo.hpp>
#include <termin/render/frame_uniforms.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>

using namespace termin;

template <class Block>
void begin_block(const char* resource) {
    std::printf("block %s %zu\n", resource, sizeof(Block));
}

#define FIELD(Block, member, name) std::printf("field %s %zu %zu\n", name, offsetof(Block, member), sizeof(Block::member))

void describe_blocks() {
    using Shadow = ShadowBlockStd140;
    begin_block<Shadow>("shadow_block");
    FIELD(Shadow, map_count, "u_shadow_map_count");
    FIELD(Shadow, light_space_matrix, "u_light_space_matrix");
    FIELD(Shadow, info, "u_shadow_info");
    FIELD(Shadow, camera_view_depth, "u_camera_view_depth");
    FIELD(Shadow, texel_size, "u_shadow_texel_size");
    FIELD(Shadow, uv_rect, "u_shadow_uv_rect");
    FIELD(Shadow, first_map, "u_shadow_first");

    using Frame = EnginePerFrameStd140;
    begin_block<Frame>("per_frame");
    FIELD(Frame, u_view, "u_view");
    FIELD(Frame, u_projection, "u_projection");
    FIELD(Frame, u_view_projection, "u_view_projection");
    FIELD(Frame, u_inv_view, "u_inv_view");
    FIELD(Frame, u_inv_proj, "u_inv_proj");
    FIELD(Frame, u_camera_position, "u_camera_position");
    FIELD(Frame, u_resolution, "u_resolution");
    FIELD(Frame, u_near, "u_near");
    FIELD(Frame, u_far, "u_far");

    // Several float4 fields span multiple C++ members.
    using Lights = LightingUBOData;
    begin_block<Lights>("lighting");
    FIELD(Lights, lights, "u_lights");
    std::printf("field u_ambient_data %zu %zu\n", offsetof(Lights, ambient_color),
                sizeof(Lights::ambient_color) + sizeof(Lights::ambient_intensity));
    std::printf("field u_camera_light_count %zu %zu\n", offsetof(Lights, camera_position),
                sizeof(Lights::camera_position) + sizeof(Lights::light_count));
    std::printf("field u_shadow_settings %zu %zu\n", offsetof(Lights, shadow_method),
                offsetof(Lights, environment_lighting_enabled) + sizeof(float) - offsetof(Lights, shadow_method));
    using Grid = SkyVisibilityStd140;
    std::printf("field u_sky_origin_spacing %zu %zu\n", offsetof(Lights, sky_visibility.origin),
                sizeof(Grid::origin) + sizeof(Grid::spacing));
    std::printf("field u_sky_size_columns %zu %zu\n", offsetof(Lights, sky_visibility.size),
                sizeof(Grid::size) + sizeof(Grid::columns));
    FIELD(Lights, sky_visibility.indirect_scale, "u_indirect_scale");
    FIELD(Lights, clusters.clip, "u_cluster_clip");
    std::printf("field u_cluster_depth %zu %zu\n", offsetof(Lights, clusters.depth_scale),
                offsetof(Lights, clusters.words) - offsetof(Lights, clusters.depth_scale));
    FIELD(Lights, clusters.words, "u_cluster_masks");
    FIELD(Lights, contacts.segments, "u_contact_segments");
    FIELD(Lights, contacts.masks, "u_contact_masks");
    std::printf("field u_probe_atlas %zu %zu\n", offsetof(Lights, probe_volumes.width),
                offsetof(ProbeVolumesStd140, volumes));
    FIELD(Lights, probe_volumes.volumes, "u_probe_volumes");
}
#undef FIELD

int main() {
    static_assert(std::endian::native == std::endian::little);
    static_assert(sizeof(float) == 4 && sizeof(int) == 4);
    describe_blocks();

    Mat44f view = Mat44f::identity();
    view(3, 1) = 5.0f;
    std::array<ShadowMapArrayEntry, 2> maps{};
    for (int i = 0; i != 2; ++i) {
        auto& m = maps[i];
        m.depth_tex2.id = i + 1;
        m.width = 2048 >> i;
        m.height = 1024 >> i;
        m.light_index = 3;
        m.cascade_index = i;
        m.cascade_split_near = i == 0 ? 0.25f : 8.0f;
        m.cascade_split_far = i == 0 ? 8.0f : 32.0f;
        m.light_space_matrix = Mat44f::identity();
        m.light_space_matrix(3, 0) = -2.0f - i;
    }
    std::array<Light, 4> lights{};
    lights[3].shadows.bias = 0.0;
    const auto block = pack_shadow_block(maps, lights, view, maps.size()).block;
    const auto bytes = std::bit_cast<std::array<unsigned char, sizeof(block)>>(block);
    std::printf("bytes ");
    for (unsigned char byte : bytes)
        std::printf("%02x", static_cast<unsigned>(byte));
    std::putchar('\n');
    return std::ferror(stdout) ? 1 : 0;
}

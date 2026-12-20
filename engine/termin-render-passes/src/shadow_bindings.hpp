#pragma once

#include <algorithm>
#include <array>
#include <span>

#include <termin/lighting/light.hpp>
#include <termin/lighting/lighting_upload.hpp>
#include <tgfx2/descriptors.hpp>

namespace termin {

    // Match termin_shadow_data.slang. IDs up to 128 are exact in float32.
    struct ShadowBlockStd140 {
        int map_count;
        int padding[3];
        float light_space_matrix[MAX_SHADOW_MAPS][4][4];
        float info[MAX_SHADOW_MAPS][4]; // light, cascade/face, near, far
        float camera_view_depth[4];
        float texel_size[MAX_SHADOW_MAPS][4];
        float uv_rect[MAX_SHADOW_MAPS][4];
        int first_map[64]; // index + 1, packed as 16 int4 vectors
    };
    static_assert(sizeof(ShadowBlockStd140) == SHADOW_BLOCK_STD140_SIZE);

    struct ShadowBindings {
        ShadowBlockStd140 block{};
        std::array<tgfx::TextureHandle, MAX_SHADOW_TEXTURES> textures{};
        size_t count = 0;
    };

    inline ShadowBindings pack_shadow_block(std::span<const ShadowMapArrayEntry> maps,
                                               std::span<const Light> lights,
                                               const Mat44f& view,
                                               size_t max_textures) {
        ShadowBindings bindings;
        auto& block = bindings.block;
        const auto count = std::min(maps.size(), size_t{MAX_SHADOW_MAPS});
        for (size_t i = 0; i < count; ++i) {
            const auto& map = maps[i];
            size_t slot = 0;
            while (slot < bindings.count && bindings.textures[slot].id != map.depth_tex2.id) ++slot;
            if (slot == bindings.count) {
                if (slot >= std::min(max_textures, bindings.textures.size())) break;
                bindings.textures[bindings.count++] = map.depth_tex2;
            }
            ++block.map_count;
            block.texel_size[i][3] = float(slot);
            if (map.atlas_width && map.atlas_height) {
                block.uv_rect[i][0] = float(map.width) / map.atlas_width;
                block.uv_rect[i][1] = float(map.height) / map.atlas_height;
                block.uv_rect[i][2] = float(map.atlas_x) / map.atlas_width;
                block.uv_rect[i][3] = float(map.atlas_y) / map.atlas_height;
            }
            // Mat44f is column-major. termin_shadow_data consumes four explicit rows.
            for (int row = 0; row < 4; ++row) {
                for (int col = 0; col < 4; ++col) {
                    block.light_space_matrix[i][row][col] = map.light_space_matrix(col, row);
                }
            }
            block.info[i][0] = float(map.light_index);
            block.info[i][1] = float(map.cascade_index);
            block.info[i][2] = map.cascade_split_near;
            block.info[i][3] = map.cascade_split_far;
            if (map.light_index >= 0 && map.light_index < 64 && !block.first_map[map.light_index])
                block.first_map[map.light_index] = int(i + 1);
            block.texel_size[i][0] = map.width > 0 ? 1.0f / static_cast<float>(map.width) : 0.0f;
            block.texel_size[i][1] = map.height > 0 ? 1.0f / static_cast<float>(map.height) : 0.0f;
            // Cascades of the same light share its receiver bias. Use the
            // spare z lane to keep the shadow block layout unchanged.
            if (map.light_index >= 0 && static_cast<size_t>(map.light_index) < lights.size())
                block.texel_size[i][2] = static_cast<float>(lights[map.light_index].shadows.bias);
        }
        for (int col = 0; col < 4; ++col) {
            block.camera_view_depth[col] = view(col, 1);
        }
        return bindings;
    }

    inline uint64_t shadowed_light_mask(const ShadowBlockStd140& block, std::span<const Light> lights) {
        uint64_t mask = 0;
        for (int i = 0; i < block.map_count; ++i) {
            const int index = int(block.info[i][0]);
            if (index < 0 || index >= 64 || size_t(index) >= lights.size() || block.info[i][1] != 0)
                continue;
            const int faces = lights[index].type == LightType::Point ? 6 : 1;
            bool complete = i + faces <= block.map_count;
            for (int face = 1; complete && face < faces; ++face)
                complete = block.info[i + face][0] == index && block.info[i + face][1] == face;
            if (complete) mask |= uint64_t{1} << index;
        }
        return mask;
    }

    inline tgfx::SamplerDesc shadow_comparison_sampler_desc() {
        tgfx::SamplerDesc sampler;
        sampler.min_filter = tgfx::FilterMode::Linear;
        sampler.mag_filter = tgfx::FilterMode::Linear;
        sampler.mip_filter = tgfx::FilterMode::Nearest;
        sampler.address_u = tgfx::AddressMode::ClampToEdge;
        sampler.address_v = tgfx::AddressMode::ClampToEdge;
        sampler.address_w = tgfx::AddressMode::ClampToEdge;
        sampler.compare_enable = true;
        sampler.compare_op = tgfx::CompareOp::LessEqual;
        return sampler;
    }

} // namespace termin

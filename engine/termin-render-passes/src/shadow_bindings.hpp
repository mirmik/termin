#pragma once

#include <algorithm>
#include <span>

#include <termin/lighting/light.hpp>
#include <termin/lighting/lighting_upload.hpp>
#include <tgfx2/descriptors.hpp>

namespace termin {

    // Per-map scalars are padded to vec4 stride in the shared shader ABI.
    struct ShadowBlockStd140 {
        int map_count;
        int padding[3];
        float light_space_matrix[MAX_SHADOW_MAPS][4][4];
        int light_index[MAX_SHADOW_MAPS][4];
        int cascade_index[MAX_SHADOW_MAPS][4];
        float split_near[MAX_SHADOW_MAPS][4];
        float split_far[MAX_SHADOW_MAPS][4];
        float camera_view_depth[4];
        float texel_size[MAX_SHADOW_MAPS][4];
    };
    static_assert(sizeof(ShadowBlockStd140) == SHADOW_BLOCK_STD140_SIZE);

    inline ShadowBlockStd140 pack_shadow_block(std::span<const ShadowMapArrayEntry> maps,
                                               std::span<const Light> lights,
                                               const Mat44f& view,
                                               size_t max_maps) {
        ShadowBlockStd140 block{};
        const auto count = std::min({maps.size(), max_maps, size_t{MAX_SHADOW_MAPS}});
        block.map_count = static_cast<int>(count);
        for (size_t i = 0; i < count; ++i) {
            const auto& map = maps[i];
            // Mat44f is column-major. termin_shadow_data consumes four explicit rows.
            for (int row = 0; row < 4; ++row) {
                for (int col = 0; col < 4; ++col) {
                    block.light_space_matrix[i][row][col] = map.light_space_matrix(col, row);
                }
            }
            block.light_index[i][0] = map.light_index;
            block.cascade_index[i][0] = map.cascade_index;
            block.split_near[i][0] = map.cascade_split_near;
            block.split_far[i][0] = map.cascade_split_far;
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
        return block;
    }

    inline uint64_t shadowed_light_mask(const ShadowBlockStd140& block, std::span<const Light> lights) {
        uint64_t mask = 0;
        for (int i = 0; i < block.map_count; ++i) {
            const int index = block.light_index[i][0];
            if (index < 0 || index >= 64 || size_t(index) >= lights.size() || block.cascade_index[i][0] != 0)
                continue;
            const int faces = lights[index].type == LightType::Point ? 6 : 1;
            bool complete = i + faces <= block.map_count;
            for (int face = 1; complete && face < faces; ++face)
                complete = block.light_index[i + face][0] == index && block.cascade_index[i + face][0] == face;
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

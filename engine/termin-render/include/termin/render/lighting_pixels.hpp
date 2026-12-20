#pragma once

#include <core/tc_baked_lighting.h>
#include <termin/render/render_export.hpp>

#include <memory>
#include <span>
#include <stop_token>
#include <vector>

namespace termin {
    struct alignas(16) SkyVisibilityStd140 {
        float origin[3];
        float spacing;
        float size[3];
        float columns;
        // W = 0 for R8/RGB, 1 for SH, atlas height + 1 for SH with BSP.
        float indirect_scale[4];
    };
    static_assert(sizeof(SkyVisibilityStd140) == 48);

    struct alignas(16) ProbeVolumeStd140 {
        float origin[3], spacing;
        float size[3], columns;
        float lower[3], first_row;
        float upper[3], blend_distance;
    };
    static_assert(sizeof(ProbeVolumeStd140) == 64);

    struct alignas(16) ProbeVolumesStd140 {
        float width, height, count, reserved;
        ProbeVolumeStd140 volumes[TC_MAX_LIGHT_PROBE_VOLUMES];
    };

    struct SkyVisibilityParams {
        SkyVisibilityStd140 base;
        ProbeVolumesStd140 local;
    };

    // All grids share one sampler. Each occupies complete rows of XY tiles
    // followed by the rows of its own BSP. Layout is also used for preflight
    // before allocating a large bake or decoding a file.
    struct ProbeAtlasGrid {
        uint32_t width, height, layers, nodes;
    };
    struct ProbeAtlasLayout {
        uint32_t width, height;
        struct Placement {
            uint32_t columns, first_row, node_row;
        } grids[TC_MAX_LIGHT_PROBE_VOLUMES + 1];
    };
    RENDER_API bool plan_probe_atlas(std::span<const ProbeAtlasGrid> grids, uint32_t limit, ProbeAtlasLayout& out);
    RENDER_API bool plan_probe_atlas(const tc_sky_visibility& field, uint32_t limit, ProbeAtlasLayout& out);

    struct alignas(16) LightmapParams {
        float unpack_scale[4];
    };
    static_assert(sizeof(LightmapParams) == 16);

    // CPU-only data for a single immutable bake. The atlas layout depends
    // on the texture dimension limit, even for identical source samples.
    struct LightingPixels {
        uint32_t limit = 0;
        uint32_t sky_width = 0, sky_height = 0;
        SkyVisibilityParams sky_params{};
        LightmapParams lightmap_params{};
        std::vector<uint8_t> sky;
        std::vector<uint16_t> lightmap;
    };

    RENDER_API bool
    pack_sky_visibility(const tc_sky_visibility* field, uint32_t limit, LightingPixels& out, std::stop_token stop = {});
    RENDER_API bool
    pack_lightmap(const tc_sky_visibility& field, uint32_t limit, LightingPixels& out, std::stop_token stop = {});

    // Only the version owns cached pixels. Preparation retains no scene or
    // graphics device and never publishes an incomplete pair.
    RENDER_API bool prepare_lighting_pixels(const tc_baked_lighting* version, uint32_t limit, std::stop_token stop);
    RENDER_API std::shared_ptr<const LightingPixels> prepared_lighting_pixels(const tc_baked_lighting* version,
                                                                              uint32_t limit);
} // namespace termin

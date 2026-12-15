#pragma once

#include <core/tc_baked_lighting.h>
#include <termin/render/render_export.hpp>

#include <memory>
#include <stop_token>
#include <vector>

namespace termin {
    struct alignas(16) SkyVisibilityStd140 {
        float origin[3];
        float spacing;
        float size[3];
        float columns;
        // RGB unpack scale, zero for visibility-only R8 atlases. W selects SH.
        float indirect_scale[4];
    };
    static_assert(sizeof(SkyVisibilityStd140) == 48);

    struct alignas(16) LightmapParams {
        float unpack_scale[4];
    };
    static_assert(sizeof(LightmapParams) == 16);

    // CPU-only data for a single immutable bake. The atlas layout depends
    // on the texture dimension limit, even for identical source samples.
    struct LightingPixels {
        uint32_t limit = 0;
        uint32_t sky_width = 0, sky_height = 0;
        SkyVisibilityStd140 sky_params{};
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

#pragma once

#include <cstdint>

#include <termin/render_passes/export.h>
#include <tgfx2/handles.hpp>

struct tc_sky_visibility;

namespace tgfx {
    class IRenderDevice;
}

namespace termin {

    struct MaterialPipelinePassContract;

    // Both consumers use the same static mesh, UV and lightmap bindings.
    // The base contract remains available for regular draws in the same pass.
    TERMIN_RENDER_PASSES_API MaterialPipelinePassContract
    lightmapped_surface_contract(MaterialPipelinePassContract base);

    struct alignas(16) LightmapParams {
        float unpack_scale[4];
    };
    static_assert(sizeof(LightmapParams) == 16);

    class TERMIN_RENDER_PASSES_API LightmapTexture {
    public:
        LightmapTexture() = default;
        ~LightmapTexture();
        LightmapTexture(const LightmapTexture&) = delete;
        LightmapTexture& operator=(const LightmapTexture&) = delete;

        bool prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field);
        void destroy();

        tgfx::TextureHandle texture() const { return texture_; }
        tgfx::SamplerHandle sampler() const { return sampler_; }
        const LightmapParams& params() const { return params_; }

    private:
        tgfx::IRenderDevice* device_ = nullptr;
        tgfx::TextureHandle texture_{};
        tgfx::SamplerHandle sampler_{};
        LightmapParams params_{};
        uint64_t revision_ = 0;
    };

} // namespace termin

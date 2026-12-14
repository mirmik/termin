#pragma once

#include <cstdint>
#include <memory>

#include <termin/render_passes/export.h>
#include <tgfx2/handles.hpp>

struct tc_sky_visibility;

namespace tgfx {
    class IRenderDevice;
}

namespace termin {

    namespace detail {
        template <class Params> struct LightingTexture;
    }

    struct MaterialPipelinePassContract;

    // Both consumers use the same static mesh, UV and lightmap bindings.
    // The base contract remains available for regular draws in the same pass.
    TERMIN_RENDER_PASSES_API MaterialPipelinePassContract
    lightmapped_surface_contract(MaterialPipelinePassContract base);

    struct alignas(16) LightmapParams {
        float unpack_scale[4];
    };
    static_assert(sizeof(LightmapParams) == 16);

    // As with the sky grid, passes share a device image only while retained.
    // Serialize prepare and destruction with device use. Parameter references
    // last until replacement.
    class TERMIN_RENDER_PASSES_API LightmapTexture {
    public:
        LightmapTexture() = default;
        ~LightmapTexture();
        LightmapTexture(const LightmapTexture&) = delete;
        LightmapTexture& operator=(const LightmapTexture&) = delete;

        bool prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field);
        void destroy();

        tgfx::TextureHandle texture() const;
        tgfx::SamplerHandle sampler() const;
        const LightmapParams& params() const;

    private:
        std::shared_ptr<detail::LightingTexture<LightmapParams>> image_;
    };

} // namespace termin

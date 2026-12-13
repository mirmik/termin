#pragma once

#include <cstdint>

#include <termin/render_passes/export.h>
#include <tgfx2/handles.hpp>

struct tc_sky_visibility;

namespace tgfx {
    class IRenderDevice;
}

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

    // The scene owns the CPU samples. Each pass caches only the device-local
    // representation and a process-unique revision, never a borrowed scene pointer.
    class TERMIN_RENDER_PASSES_API SkyVisibilityAtlas {
    public:
        SkyVisibilityAtlas() = default;
        ~SkyVisibilityAtlas();
        SkyVisibilityAtlas(const SkyVisibilityAtlas&) = delete;
        SkyVisibilityAtlas& operator=(const SkyVisibilityAtlas&) = delete;

        bool prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field, bool forward_surface);
        void destroy();

        tgfx::TextureHandle texture() const { return texture_; }
        tgfx::SamplerHandle sampler() const { return sampler_; }
        const SkyVisibilityStd140& params() const { return params_; }

    private:
        tgfx::IRenderDevice* device_ = nullptr;
        tgfx::TextureHandle texture_{};
        tgfx::SamplerHandle sampler_{};
        SkyVisibilityStd140 params_{};
        uint64_t revision_ = 0;
        uint64_t warned_revision_ = 0;
    };

} // namespace termin

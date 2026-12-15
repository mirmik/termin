#pragma once

#include <cstdint>
#include <memory>

#include <termin/render/lighting_pixels.hpp>
#include <termin/render_passes/export.h>
#include <tgfx2/handles.hpp>

namespace tgfx {
    class IRenderDevice;
}

namespace termin {

    namespace detail {
        template <class Params> struct LightingTexture;
    }

    // The caller retains the CPU samples through prepare. Passes share the
    // uploaded image by device and nonzero revision. Serialize prepare and
    // destruction with device use. Parameter references last until replacement.
    class TERMIN_RENDER_PASSES_API SkyVisibilityAtlas {
    public:
        SkyVisibilityAtlas() = default;
        ~SkyVisibilityAtlas();
        SkyVisibilityAtlas(const SkyVisibilityAtlas&) = delete;
        SkyVisibilityAtlas& operator=(const SkyVisibilityAtlas&) = delete;

        bool prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field, bool forward_surface,
                     const tc_baked_lighting* version = nullptr);
        void destroy();

        tgfx::TextureHandle texture() const;
        tgfx::SamplerHandle sampler() const;
        const SkyVisibilityStd140& params() const;

    private:
        std::shared_ptr<detail::LightingTexture<SkyVisibilityStd140>> image_;
        uint64_t warned_revision_ = 0;
    };

} // namespace termin

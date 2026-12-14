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

    struct alignas(16) SkyVisibilityStd140 {
        float origin[3];
        float spacing;
        float size[3];
        float columns;
        // RGB unpack scale, zero for visibility-only R8 atlases. W selects SH.
        float indirect_scale[4];
    };
    static_assert(sizeof(SkyVisibilityStd140) == 48);

    // The caller retains the CPU samples through prepare. Passes share the
    // uploaded image by device and nonzero revision. Serialize prepare and
    // destruction with device use. Parameter references last until replacement.
    class TERMIN_RENDER_PASSES_API SkyVisibilityAtlas {
    public:
        SkyVisibilityAtlas() = default;
        ~SkyVisibilityAtlas();
        SkyVisibilityAtlas(const SkyVisibilityAtlas&) = delete;
        SkyVisibilityAtlas& operator=(const SkyVisibilityAtlas&) = delete;

        bool prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field, bool forward_surface);
        void destroy();

        tgfx::TextureHandle texture() const;
        tgfx::SamplerHandle sampler() const;
        const SkyVisibilityStd140& params() const;

    private:
        std::shared_ptr<detail::LightingTexture<SkyVisibilityStd140>> image_;
        uint64_t warned_revision_ = 0;
    };

} // namespace termin

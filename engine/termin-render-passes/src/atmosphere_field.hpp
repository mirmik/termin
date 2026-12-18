#pragma once

#include <memory>
#include <span>
#include <termin/lighting/lighting_ubo.hpp>
#include <tgfx2/handles.hpp>

struct tc_atmosphere;
namespace tgfx {
    class IRenderDevice;
}

namespace termin::atmosphere_detail {
    struct Layer {
        float bottom, top, feather, density;
        float inverse_scale, coverage, shift_x, shift_y;
    };

    struct Region {
        float center[3], feather;
        float radii[3];
        uint32_t layers;
    };
    static_assert(sizeof(Layer) == 32 && sizeof(Region) == 32);

    // Mirrors TerminAtmosphere in termin_atmosphere.slang. Wind phase is
    // reduced once in double precision for every consumer of this field.
    struct Field {
        float scattering_color[3], local_density;
        Layer lower, upper;
        Region local_fog, gap;
    };
    static_assert(sizeof(Field) == 144);
    Field pack_field(const tc_atmosphere* atmosphere);
    int select_sun(std::span<const Light> lights);

    class NoiseTile {
        tgfx::IRenderDevice* device_ = nullptr;
        std::weak_ptr<const void> lifetime_;

    public:
        tgfx::TextureHandle texture{};
        tgfx::SamplerHandle sampler{};

        NoiseTile() = default;
        NoiseTile(const NoiseTile&) = delete;
        NoiseTile& operator=(const NoiseTile&) = delete;
        ~NoiseTile() {
            destroy();
        }
        bool prepare(tgfx::IRenderDevice& device);
        void destroy();
    };
} // namespace termin::atmosphere_detail

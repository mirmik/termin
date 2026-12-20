#pragma once

#include <memory>
#include <span>
#include <termin/render/atmosphere_gpu.hpp>
#include <termin/lighting/lighting_ubo.hpp>
#include <tgfx2/handles.hpp>

namespace tgfx {
    class IRenderDevice;
}

namespace termin::atmosphere_detail {
    Field pack_field(const tc_atmosphere* atmosphere, bool extinction_only = false);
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

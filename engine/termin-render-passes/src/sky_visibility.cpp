#include <termin/lighting/sky_visibility.hpp>

#include "lighting_texture.hpp"

#include <algorithm>

#include <tgfx2/i_render_device.hpp>

namespace termin {

    using SkyImage = detail::LightingTexture<SkyVisibilityParams>;

    SkyVisibilityAtlas::~SkyVisibilityAtlas() = default;

    tgfx::TextureHandle SkyVisibilityAtlas::texture() const {
        return image_ && !image_->lifetime.expired() ? image_->texture : tgfx::TextureHandle{};
    }

    tgfx::SamplerHandle SkyVisibilityAtlas::sampler() const {
        return image_ && !image_->lifetime.expired() ? image_->sampler : tgfx::SamplerHandle{};
    }

    const SkyVisibilityParams& SkyVisibilityAtlas::params() const {
        static constexpr SkyVisibilityParams empty{};
        return image_ ? image_->params : empty;
    }

    void SkyVisibilityAtlas::destroy() {
        image_.reset();
    }

    bool SkyVisibilityAtlas::prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field,
                                     const tc_baked_lighting* version) {
        if (image_ && !image_->belongs_to(device))
            destroy();
        const uint64_t revision = field ? field->revision : 0;
        // The neutral texture is always the same. A hand-built field with
        // revision zero has no identity and must never alias it or another field.
        const bool shareable = !field || revision != 0;
        if (image_ && image_->cache && image_->revision == revision && shareable)
            return true;
        auto cache = shareable ? device.get_or_create_cache<SkyImage::Cache>() : nullptr;
        if (cache) {
            if (auto held = cache->find(revision)) {
                image_ = std::move(held);
                return true;
            }
        }

        const auto limit = std::min(device.capabilities().max_texture_dimension_2d, 4096u);
        auto ready = tc_baked_lighting_field(version) == field ? prepared_lighting_pixels(version, limit) : nullptr;
        LightingPixels local;
        if (!ready && !pack_sky_visibility(field, limit, local))
            return false;
        const auto& packed = ready ? *ready : local;
        tgfx::TextureDesc desc;
        desc.width = packed.sky_width;
        desc.height = packed.sky_height;
        desc.format = field && (field->sh || field->indirect) ? tgfx::PixelFormat::RGBA16F : tgfx::PixelFormat::R8_UNorm;
        desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopyDst;
        auto replacement = SkyImage::upload(device, revision, std::move(cache), packed.sky_params, desc, packed.sky);
        if (!replacement)
            return false;
        image_ = std::move(replacement);
        return true;
    }

} // namespace termin

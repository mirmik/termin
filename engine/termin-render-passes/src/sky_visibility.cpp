#include <termin/lighting/sky_visibility.hpp>

#include "lighting_texture.hpp"

#include <algorithm>

#include <tcbase/tc_log.hpp>
#include <tgfx2/i_render_device.hpp>

namespace termin {

    using SkyImage = detail::LightingTexture<SkyVisibilityStd140>;

    SkyVisibilityAtlas::~SkyVisibilityAtlas() = default;

    tgfx::TextureHandle SkyVisibilityAtlas::texture() const {
        return image_ && !image_->lifetime.expired() ? image_->texture : tgfx::TextureHandle{};
    }

    tgfx::SamplerHandle SkyVisibilityAtlas::sampler() const {
        return image_ && !image_->lifetime.expired() ? image_->sampler : tgfx::SamplerHandle{};
    }

    const SkyVisibilityStd140& SkyVisibilityAtlas::params() const {
        static constexpr SkyVisibilityStd140 empty{};
        return image_ ? image_->params : empty;
    }

    void SkyVisibilityAtlas::destroy() {
        image_.reset();
        warned_revision_ = 0;
    }

    bool SkyVisibilityAtlas::prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field, bool forward_surface,
                                     const tc_baked_lighting* version) {
        if (image_ && !image_->belongs_to(device))
            destroy();
        const uint64_t revision = field ? field->revision : 0;
        // The neutral texture is always the same. A hand-built field with
        // revision zero has no identity and must never alias it or another field.
        const bool shareable = !field || revision != 0;
        // A surface can become visible after another material has already
        // caused the pass to upload this grid.
        if (field && forward_surface && warned_revision_ != revision) {
            const auto target = device.shader_artifact_target();
            if (target == tgfx::ShaderArtifactTarget::OpenGL330 || target == tgfx::ShaderArtifactTarget::WebGL2) {
                tc::Log::warn("[SkyVisibility] Standard forward surface on %s has no free sampler for the baked grid",
                              tgfx::shader_artifact_target_name(target));
                warned_revision_ = revision;
            }
        }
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

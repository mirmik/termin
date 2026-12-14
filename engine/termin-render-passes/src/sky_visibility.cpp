#include <termin/lighting/sky_visibility.hpp>

#include "lighting_texture.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include <core/tc_scene_render_state.h>
#include <tcbase/tc_log.hpp>
#include <tgfx2/float16.hpp>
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

    bool SkyVisibilityAtlas::prepare(tgfx::IRenderDevice& device, const tc_sky_visibility* field, bool forward_surface) {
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

        // A neutral descriptor is still required by backends such as WebGPU
        // when the shader skips the texture read because spacing is zero.
        const uint32_t nx = field ? field->size_x : 1;
        const uint32_t ny = field ? field->size_y : 1;
        const uint32_t nz = field ? field->size_z : 1;
        const uint32_t planes = field && field->sh ? 4u : 1u;
        const uint32_t limit = std::min(device.capabilities().max_texture_dimension_2d, 4096u);
        if (!nx || !ny || !nz || nz > (limit / nx) * (limit / ny) / planes) {
            tc::Log::error("[SkyVisibility] %u x %u x %u grid with %u planes exceeds the device's %u x %u atlas",
                           nx, ny, nz, planes, limit, limit);
            return false;
        }
        const uint32_t layers = nz * planes;
        const uint32_t rows = (layers + limit / nx - 1) / (limit / nx);
        const uint32_t columns = (layers + rows - 1) / rows;
        const float* samples = field ? (field->sh ? field->sh : field->indirect) : nullptr;
        tgfx::TextureDesc desc;
        desc.width = nx * columns;
        desc.height = ny * rows;
        desc.format = samples ? tgfx::PixelFormat::RGBA16F : tgfx::PixelFormat::R8_UNorm;
        desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::CopyDst;
        const size_t stride = samples ? 4 * sizeof(uint16_t) : 1;
        std::vector<uint8_t> pixels(desc.width * desc.height * stride, samples ? 0 : 255);
        SkyVisibilityStd140 params{};
        if (field) {
            std::copy_n(field->origin, 3, params.origin);
            params.spacing = field->spacing;
            params.size[0] = static_cast<float>(nx);
            params.size[1] = static_cast<float>(ny);
            params.size[2] = static_cast<float>(nz);
            params.columns = static_cast<float>(columns);
            params.indirect_scale[3] = field->sh ? 1.0f : 0.0f;
            if (samples) {
                // Keep ordinary HDR data unscaled. For a very bright channel,
                // map its absolute peak across all planes to a finite binary16 value.
                float peak[3]{};
                for (size_t i = 0; i < nx * ny * layers * 3; i += 3) {
                    for (uint32_t c = 0; c < 3; ++c)
                        peak[c] = std::max(peak[c], std::abs(samples[i + c]));
                }
                for (uint32_t c = 0; c < 3; ++c)
                    params.indirect_scale[c] = std::max(1.0f, peak[c] / 32768.0f);
            }
            // Host data is probe-major. Each atlas plane contains the full
            // Z range of one coefficient, in DC, X, Y, Z order.
            for (uint32_t layer = 0; layer < layers; ++layer) {
                const uint32_t plane = layer / nz;
                const uint32_t z = layer % nz;
                const uint32_t tile_offset = layer / columns * ny * desc.width + layer % columns * nx;
                for (uint32_t y = 0; y < ny; ++y) {
                    const uint32_t first = (z * ny + y) * nx;
                    auto* row = pixels.data() + (tile_offset + y * desc.width) * stride;
                    if (!samples) {
                        std::memcpy(row, field->values + first, nx);
                        continue;
                    }
                    for (uint32_t x = 0; x < nx; ++x) {
                        const auto* rgb = samples + 3 * ((first + x) * planes + plane);
                        const uint16_t rgba[] = {
                            tgfx::float_to_half(plane == 0 ? field->values[first + x] / 255.0f : 0.0f),
                            tgfx::float_to_half(rgb[0] / params.indirect_scale[0]),
                            tgfx::float_to_half(rgb[1] / params.indirect_scale[1]),
                            tgfx::float_to_half(rgb[2] / params.indirect_scale[2]),
                        };
                        std::memcpy(row + x * stride, rgba, sizeof(rgba));
                    }
                }
            }
        }

        auto replacement = SkyImage::upload(device, revision, std::move(cache), params, desc, pixels);
        if (!replacement)
            return false;
        image_ = std::move(replacement);
        return true;
    }

} // namespace termin
